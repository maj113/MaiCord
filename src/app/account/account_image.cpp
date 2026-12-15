#include "maicord/app/account/account_image.hpp"

#include "maicord/app/chat/messages/snapshot_cache.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/crypto/random.hpp"

#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {

constexpr u8 kMagic[4] = {'M', 'C', 'A', 'I'};
constexpr u32 kVersion = 1;
// magic, version, kind and section count, profile, layout, save time, nonce; then the section sizes.
constexpr u32 kFixedHeaderBytes = 52;
// Clock skew a saved image may show against this machine's clock, as for the shell.
constexpr u64 kFutureSkewMs = 24ull * 60 * 60 * 1000;

constexpr u32 align16(u32 value) noexcept { return (value + 15u) & ~15u; }

u32 header_bytes(u32 sections) noexcept { return align16(kFixedHeaderBytes + sections * 4); }

// Section i's nonce: the file's nonce with i in its last word.
void section_nonce(const u8* base, u32 index, u8 (&nonce)[kAesGcmNonceBytes]) noexcept {
    copy_bytes(nonce, base, kAesGcmNonceBytes);
    byte_store_le32(nonce + 8, byte_load_le32(nonce + 8) ^ index);
}

// The layout of `count` sections of `sizes` after the header; the file bytes, 0 past the maximum.
u32 place(AccountImage* image, const u32* sizes, u32 count) noexcept {
    u64 at = header_bytes(count);
    for (u32 i = 0; i < count; ++i) {
        image->offsets[i] = static_cast<u32>(at);
        image->sizes[i] = sizes[i];
        at = align16(static_cast<u32>(minimum<u64>(at + sizes[i] + kAesGcmTagBytes, kAccountImageMaximumBytes)));
    }
    image->section_count = count;
    return at < kAccountImageMaximumBytes ? static_cast<u32>(at) : 0;
}

}

bool account_image_layout(AccountImage* image, ConstSlice<u32> sizes) noexcept {
    if (sizes.count > kAccountImageMaximumSections) return false;
    const u32 bytes = place(image, sizes.data, sizes.count);
    image->data = bytes ? commit_pages<u8>(bytes) : nullptr;
    if (!image->data) {
        reset_value(image);
        return false;
    }
    image->capacity = image->bytes = bytes;
    return true;
}

void account_image_release(AccountImage* image) noexcept {
    if (image->data) file_persistence_secure_release(image->data, image->capacity);
    reset_value(image);
}

bool account_image_save(const wchar_t* path, AccountImage* image, const StartupShellKey& key, AccountImageKind kind,
                        u64 layout, u64 saved_unix_ms) noexcept {
    if (!image->data || !key.aead.storage.data) return false;
    u8* header = image->data;
    const u32 aad = header_bytes(image->section_count);
    clear_bytes(header, aad);
    copy_bytes(header, kMagic, 4);
    byte_store_le32(header + 4, kVersion);
    header[8] = static_cast<u8>(kind);
    header[9] = static_cast<u8>(image->section_count);
    byte_store_le64(header + 16, key.profile_id);
    byte_store_le64(header + 24, layout);
    byte_store_le64(header + 32, saved_unix_ms);
    if (!secure_random_fill({header + 40, kAesGcmNonceBytes}).ok()) return false;
    for (u32 i = 0; i < image->section_count; ++i)
        byte_store_le32(header + kFixedHeaderBytes + i * 4, image->sizes[i]);
    for (u32 i = 0; i < image->section_count; ++i) {
        u8 nonce[kAesGcmNonceBytes];
        section_nonce(header + 40, i, nonce);
        u8* section = image->data + image->offsets[i];
        const u32 bytes = image->sizes[i];
        if (!aes_gcm_encrypt(key.aead, {nonce, kAesGcmNonceBytes}, {header, aad}, {section, bytes}, {section, bytes},
                             {section + bytes, kAesGcmTagBytes})
                 .ok())
            return false;
    }
    const u32 length = wide_length(path, kAccountProfileMaximumPathCharacters);
    return length && file_persistence_write_atomic(path, length, {image->data, image->bytes}, false).ok();
}

AccountImageError account_image_load(const wchar_t* path, AccountImageKind kind, u64 profile_id, u64 layout,
                                     u64 now_unix_ms, const StartupShellKey& key, AccountImage* image) noexcept {
    using E = AccountImageError;
    reset_value(image);
    const FileHandle file = file_open(path, {FileAccess::read, FileCreate::existing, kFileShareRead | kFileShareDelete,
                                             kFileSequential});
    if (file == INVALID_HANDLE_VALUE) return E::absent;
    u64 size = 0;
    u32 native_error = 0;
    const bool sized = file_size(file, &size) && size > kFixedHeaderBytes && size <= kAccountImageMaximumBytes;
    image->data = sized ? commit_pages<u8>(static_cast<u32>(size)) : nullptr;
    image->capacity = image->bytes = image->data ? static_cast<u32>(size) : 0;
    const bool read = image->data && file_persistence_read_complete(file, {image->data, image->bytes}, &native_error);
    file_close(file);
    E error = !sized ? E::format : !read ? E::absent : E::none;
    const u8* header = image->data;
    const u32 count = read ? header[9] : 0;
    if (error == E::none && (!bytes_equal(header, kMagic, 4) || count > kAccountImageMaximumSections ||
                             header[8] != static_cast<u8>(kind)))
        error = E::format;
    else if (error == E::none && (byte_load_le32(header + 4) != kVersion || byte_load_le64(header + 24) != layout))
        error = E::layout;
    else if (error == E::none && byte_load_le64(header + 16) != profile_id) error = E::account;
    if (error == E::none) {
        u32 sizes[kAccountImageMaximumSections];
        for (u32 i = 0; i < count; ++i) sizes[i] = byte_load_le32(header + kFixedHeaderBytes + i * 4);
        const u64 saved = byte_load_le64(header + 32);
        if (place(image, sizes, count) != image->bytes) error = E::format;
        else if (!key.aead.storage.data || key.profile_id != profile_id) error = E::tamper;
        else if (saved > now_unix_ms + kFutureSkewMs ||
                 now_unix_ms - minimum(now_unix_ms, saved) > kStartupShellMaximumAgeMs)
            error = E::expired;
    }
    for (u32 i = 0; error == E::none && i < count; ++i) {
        u8 nonce[kAesGcmNonceBytes];
        section_nonce(header + 40, i, nonce);
        u8* section = image->data + image->offsets[i];
        const u32 bytes = image->sizes[i];
        if (!aes_gcm_decrypt(key.aead, {nonce, kAesGcmNonceBytes}, {header, header_bytes(count)}, {section, bytes},
                             {section + bytes, kAesGcmTagBytes}, {section, bytes})
                 .ok())
            error = E::tamper;
    }
    if (error != E::none) account_image_release(image);
    return error;
}

namespace {

// The model's first section: the session it equals and the stores' own structs (their bindings are not used).
struct ModelHead {
    AccountModelSession session;
    ChatStateStore state;
    ReadStateStore reads;
    PrivateChannelStore conversations;
    UserStore users;
    // Every occupied guild and channel slot lies below these.
    u32 guild_extent, channel_extent;
    // The friends list's records (the eighteenth section).
    u32 relationship_count;
    // The users' appearance entries (the nineteenth section).
    u32 appearance_bytes;
    // The conversations' previews (the twentieth section).
    u32 preview_count;
    // The notification settings' bytes (the last section).
    u32 notification_bytes;
};
// The sections the stores hold, then the friends list, which the app restores itself, then the users' appearance, then
// the conversations' previews and the notification settings, which the app restores itself.
constexpr u32 kModelStoreSections = 17, kModelAppearanceSection = 18, kModelPreviewSection = 19,
              kModelNotificationSection = 20, kModelSections = 21;

struct Region {
    void* data;
    u32 bytes;
};

// The arrays of `live` holding the counts of `head` (capture: head describes live; restore: head is the saved one).
// The appearance and notification sections have no array: their writers fill them.
void model_regions(const AccountModelStores& live, const ModelHead& head, Region* out) noexcept {
    const ChatStateStore& s = *live.state;
    const ChatStateStore& h = head.state;
    ReadStateStore* reads = s.read_state;
    PrivateChannelStore* conversations = s.private_channels;
    const UserStore& u = *live.users;
    out[0] = {nullptr, sizeof(ModelHead)};
    out[1] = {s.guilds, head.guild_extent * u32{sizeof(GuildRecord)}};
    out[2] = {s.guild_order, h.guild_count * 2};
    out[3] = {s.channels, head.channel_extent * u32{sizeof(ChannelRecord)}};
    out[4] = {s.channel_order, h.channel_count * 2};
    out[5] = {s.roles, h.role_count * u32{sizeof(RoleRecord)}};
    out[6] = {s.overwrites, h.overwrite_count * u32{sizeof(PermissionOverwriteRecord)}};
    out[7] = {s.emojis, h.emoji_count * u32{sizeof(CustomEmojiRecord)}};
    out[8] = {s.emoji_roles, h.emoji_role_count * 8};
    out[9] = {s.names + usize{h.active_name_bank} * s.name_bank_bytes, h.name_used};
    out[10] = {reads ? reads->pending.data : nullptr, head.reads.count * u32{sizeof(ReadStateEntry)}};
    out[11] = {conversations ? conversations->records.data : nullptr,
               head.conversations.count * u32{sizeof(PrivateChannelRecord)}};
    out[12] = {conversations ? conversations->recipients.data : nullptr, head.conversations.recipient_count * 8};
    out[13] = {conversations ? conversations->nicknames.data : nullptr,
               head.conversations.nickname_count * u32{sizeof(PrivateNicknameRecord)}};
    out[14] = {u.records, head.users.slot_extent * u32{sizeof(UserRecord)}};
    out[15] = {u.order, head.users.count * 4};
    out[16] = {u.names + usize{head.users.active_name_bank} * u.name_bank_bytes, head.users.name_used};
    out[17] = {live.relationships ? live.relationships->records.data : nullptr,
               head.relationship_count * u32{sizeof(RelationshipRecord)}};
    out[kModelAppearanceSection] = {nullptr, head.appearance_bytes};
    out[kModelPreviewSection] = {live.previews ? live.previews->records : nullptr,
                                 head.preview_count * u32{sizeof(PrivatePreview)}};
    out[kModelNotificationSection] = {nullptr, head.notification_bytes};
}

// A RESUME brings no READY, so the users' look (server tags, name styles, decorations, nameplates, the system and bot
// marks) comes from the image. Presence does not: the activity line and custom status are left out. Each entry is
// the user (8 bytes, little endian), the length of its record (2 bytes) and user_appearance_write's record.
constexpr u32 kAppearanceEntryHead = 10, kAppearanceEntryMaximum = 512;

// The entry of the user's global appearance in `entry`; its bytes, or zero for none.
u32 appearance_entry(const UserAppearanceStore& store, u64 user, u8 (&entry)[kAppearanceEntryMaximum]) noexcept {
    const UserAppearanceRecord* record = user_appearance_find(store, user);
    if (!record) return 0;
    UserAppearance look;
    user_appearance_expand(*record, &look);
    look.fields &= ~u32{appearance_activity | appearance_custom_status};
    look.activity.bytes = look.status_emoji.bytes = 0;
    look.status_emoji_id = 0;
    look.emoji_animated = false;
    const u32 bytes = user_appearance_write(look, {entry + kAppearanceEntryHead,
                                                   kAppearanceEntryMaximum - kAppearanceEntryHead});
    if (!bytes) return 0;
    byte_store_le64(entry, user);
    entry[8] = static_cast<u8>(bytes);
    entry[9] = static_cast<u8>(bytes >> 8);
    return kAppearanceEntryHead + bytes;
}

// Writes the entries of every user of `users` to `output` (none: counts them); their bytes.
u32 write_appearance(const UserStore& users, u8* output) noexcept {
    u32 used = 0;
    u8 entry[kAppearanceEntryMaximum];
    for (u32 i = 0; i < users.slot_extent && users.appearance.count; ++i) {
        if (!users.records[i].occupied) continue;
        const u32 bytes = appearance_entry(users.appearance, users.records[i].id, entry);
        if (output) copy_bytes(output + used, entry, bytes);
        used += bytes;
    }
    return used;
}

// Adds the saved entries to the live appearance store, up to a malformed one.
void read_appearance(Slice<u8> section, UserAppearanceStore* store) noexcept {
    for (usize at = 0; section.count - at >= kAppearanceEntryHead;) {
        const u8* entry = section.data + at;
        const u64 user = byte_load_le64(entry);
        const u32 bytes = entry[8] | u32{entry[9]} << 8;
        UserAppearance look;
        if (section.count - at - kAppearanceEntryHead < bytes ||
            !user_appearance_read({entry + kAppearanceEntryHead, bytes}, user, 0, &look) ||
            !user_appearance_upsert(store, look))
            return;
        at += kAppearanceEntryHead + bytes;
    }
}

// Commits the first `required` units of one chat-state backing, as the store's own admission does.
bool back(const ChatStateStore& store, ChatStateBacking backing, u32 bank, u32& backed, u32 required) noexcept {
    if (required <= backed || !store.backing_reserve) return true;
    if (!store.backing_reserve(store.backing_context, backing, bank, required)) return false;
    backed = required;
    return true;
}

bool grow_arena(Arena& arena, usize bytes) noexcept {
    return !arena.base || bytes <= arena.offset || arena_allocate(&arena, bytes - arena.offset, 1);
}

// Commits an owned user store's records, order and names as its own growth does (store.cpp: commit_slots and
// commit_names).
bool back_users(UserStore& store, u32 slots, u32 bank, u32 name_bytes) noexcept {
    if (!store.reservation) return true;
    constexpr u32 kOrderStep = 4096;
    const u32 from = store.committed;
    const u32 to = minimum(store.capacity, (slots + kUserStoreCommitUsers - 1) / kUserStoreCommitUsers *
                                               kUserStoreCommitUsers);
    if (to > from) {
        const u32 order_from = (from + kOrderStep - 1) / kOrderStep * kOrderStep;
        const u32 order_to = minimum(store.capacity, (to + kOrderStep - 1) / kOrderStep * kOrderStep);
        if (!pages_commit_at(store.records + from, usize{to - from} * sizeof(UserRecord)) ||
            (order_to > order_from &&
             !pages_commit_at(store.order + order_from, usize{order_to - order_from} * sizeof(u32))))
            return false;
        store.committed = to;
    }
    u32& names = store.name_committed[bank];
    if (name_bytes <= names) return true;
    const u32 bytes = minimum(store.name_bank_bytes, (name_bytes + kUserStoreCommitNameBytes - 1) /
                                                         kUserStoreCommitNameBytes * kUserStoreCommitNameBytes);
    if (!pages_commit_at(store.names + usize{bank} * store.name_bank_bytes + names, bytes - names))
        return false;
    names = bytes;
    return true;
}

u32 extent(const GuildRecord* records, u32 capacity) noexcept {
    u32 end = 0;
    for (u32 i = 0; i < capacity; ++i)
        if (records[i].occupied) end = i + 1;
    return end;
}

// The saved counts fit the live stores, and each section holds exactly them.
bool model_fits(const AccountModelStores& live, const ModelHead& head, const AccountImage& image,
                const Region* regions) noexcept {
    const ChatStateStore& s = *live.state;
    const ChatStateStore& h = head.state;
    const UserStore& u = *live.users;
    const UserStore& hu = head.users;
    const ReadStateStore* reads = s.read_state;
    const PrivateChannelStore* conversations = s.private_channels;
    bool fits = h.name_bank_bytes == s.name_bank_bytes && h.active_name_bank <= 1 &&
                h.name_used <= h.name_bank_bytes && h.guild_count <= head.guild_extent &&
                head.guild_extent <= s.guild_capacity && h.channel_count <= head.channel_extent &&
                head.channel_extent <= s.channel_capacity && h.role_count <= s.role_capacity &&
                h.overwrite_count <= s.overwrite_capacity && h.emoji_count <= s.emoji_capacity &&
                h.emoji_role_count <= s.emoji_role_capacity && (s.emojis || !h.emoji_count) &&
                (s.emoji_roles || !h.emoji_role_count) && hu.name_bank_bytes == u.name_bank_bytes &&
                hu.active_name_bank <= 1 && hu.name_used <= hu.name_bank_bytes && hu.count <= hu.slot_extent &&
                hu.slot_extent <= u.capacity &&
                (reads ? head.reads.count <= reads->pending.count : !head.reads.count) &&
                (conversations ? head.conversations.count <= conversations->records.count &&
                                     head.conversations.recipient_count <= conversations->recipients.count &&
                                     head.conversations.nickname_count <= conversations->nicknames.count
                               : !head.conversations.count);
    for (u32 i = 1; fits && i < kModelSections; ++i) fits = image.sizes[i] == regions[i].bytes;
    return fits;
}

// Takes the content of `saved` (its fields from `first` to `end`, as the store marks them); the storage, capacities
// and backing stay the live store's.
template <typename Store>
void adopt_content(Store* store, const Store& saved, usize first, usize end = sizeof(Store)) noexcept {
    copy_bytes(reinterpret_cast<u8*>(store) + first, reinterpret_cast<const u8*>(&saved) + first,
               static_cast<u32>(end - first));
}

void adopt(ChatStateStore* store, const ChatStateStore& saved) noexcept {
    adopt_content(store, saved, offsetof(ChatStateStore, guild_count), offsetof(ChatStateStore, relationships));
    saturating_increment(store->guild_mutations);
    saturating_increment(store->channel_mutations);
    saturating_increment(store->permission_mutations);
    saturating_increment(store->activity_mutations);
    saturating_increment(store->emoji_mutations);
    saturating_increment(store->role_style_mutations);
    saturating_increment(store->selection_revision);
}

void adopt(ReadStateStore* store, const ReadStateStore& saved) noexcept {
    adopt_content(store, saved, offsetof(ReadStateStore, count));
    saturating_increment(store->revision);
}

// The conversations' content is its counts: the arenas stay.
void adopt(PrivateChannelStore* store, const PrivateChannelStore& saved) noexcept {
    store->sort_sequence = saved.sort_sequence;
    store->count = saved.count;
    store->recipient_count = saved.recipient_count;
    store->revision = saved.revision;
    store->nickname_count = saved.nickname_count;
    saturating_increment(store->revision);
}

// The appearance and activity stores stay the live ones: presence is not kept.
void adopt(UserStore* store, const UserStore& saved) noexcept {
    adopt_content(store, saved, offsetof(UserStore, count));
    saturating_increment(store->revision);
    saturating_increment(store->mutations);
}

}

u64 account_model_layout() noexcept {
    // The record sizes stand for their layout: a change that keeps every size needs a new constant here.
    constexpr u64 kRecords = 7;
    return kRecords << 56 ^ u64{sizeof(ModelHead)} << 40 ^ u64{sizeof(GuildRecord)} << 32 ^
           u64{sizeof(ChannelRecord)} << 24 ^ u64{sizeof(CustomEmojiRecord)} << 16 ^
           u64{sizeof(PrivateChannelRecord)} << 8 ^ u64{sizeof(UserRecord)} ^ u64{sizeof(RoleRecord)} << 4;
}

bool account_model_capture(const AccountModelStores& stores, const AccountModelSession& session,
                           AccountImage* image) noexcept {
    const ChatStateStore& state = *stores.state;
    ModelHead head;
    clear_bytes(&head, sizeof(head));
    head.session = session;
    copy_bytes(&head.state, &state, sizeof(ChatStateStore));
    if (state.read_state) copy_bytes(&head.reads, state.read_state, sizeof(ReadStateStore));
    if (state.private_channels)
        copy_bytes(&head.conversations, state.private_channels, sizeof(PrivateChannelStore));
    copy_bytes(&head.users, stores.users, sizeof(UserStore));
    head.relationship_count = stores.relationships ? stores.relationships->count : 0;
    head.preview_count = stores.previews ? stores.previews->count : 0;
    head.appearance_bytes = write_appearance(*stores.users, nullptr);
    head.notification_bytes = stores.notifications ? stores.notifications(nullptr) : 0;
    head.guild_extent = extent(state.guilds, state.guild_capacity);
    head.channel_extent = 0;
    for (u32 i = 0; i < state.channel_count; ++i)
        head.channel_extent = maximum<u32>(head.channel_extent, state.channel_order[i] + 1u);
    Region regions[kModelSections];
    model_regions(stores, head, regions);
    u32 sizes[kModelSections];
    for (u32 i = 0; i < kModelSections; ++i) sizes[i] = regions[i].bytes;
    if (!account_image_layout(image, {sizes, kModelSections})) return false;
    copy_bytes(account_image_section(*image, 0).data, &head, sizeof(head));
    for (u32 i = 1; i < kModelSections; ++i)
        if (regions[i].data && regions[i].bytes)
            copy_bytes(account_image_section(*image, i).data, regions[i].data, regions[i].bytes);
    write_appearance(*stores.users, account_image_section(*image, kModelAppearanceSection).data);
    if (head.notification_bytes)
        stores.notifications(account_image_section(*image, kModelNotificationSection).data);
    return true;
}

bool account_model_session(const AccountImage& image, AccountModelSession* session, u64* self_user_id) noexcept {
    if (image.section_count != kModelSections || image.sizes[0] != sizeof(ModelHead)) return false;
    const auto& head = *reinterpret_cast<const ModelHead*>(account_image_section(image, 0).data);
    *session = head.session;
    *self_user_id = head.state.self_user_id;
    return true;
}

bool account_model_restore(const AccountImage& image, const AccountModelStores& stores,
                           AccountModelSession* session) noexcept {
    if (image.section_count != kModelSections || image.sizes[0] != sizeof(ModelHead)) return false;
    ModelHead head;
    copy_bytes(&head, account_image_section(image, 0).data, sizeof(head));
    Region regions[kModelSections];
    model_regions(stores, head, regions);
    if (!model_fits(stores, head, image, regions)) return false;
    ChatStateStore& state = *stores.state;
    UserStore& users = *stores.users;
    ReadStateStore* reads = state.read_state;
    PrivateChannelStore* conversations = state.private_channels;
    const ChatStateStore& saved = head.state;
    if (!back(state, ChatStateBacking::channels, 0, state.channel_backed_count, head.channel_extent) ||
        !back(state, ChatStateBacking::names, saved.active_name_bank,
              state.name_backed_bytes[saved.active_name_bank], saved.name_used) ||
        !back(state, ChatStateBacking::emojis, 0, state.emoji_backed_count, saved.emoji_count) ||
        !back(state, ChatStateBacking::emoji_roles, 0, state.emoji_role_backed_count, saved.emoji_role_count) ||
        !chat_state_store_prepare_permissions(&state, saved.role_count, saved.overwrite_count) ||
        (reads && !read_state_reserve_pending(reads, head.reads.count)) ||
        (conversations &&
         (!grow_arena(conversations->record_backing,
                      usize{head.conversations.count} * sizeof(PrivateChannelRecord)) ||
          !grow_arena(conversations->recipient_backing, usize{head.conversations.recipient_count} * sizeof(u64)) ||
          !grow_arena(conversations->nickname_backing,
                      usize{head.conversations.nickname_count} * sizeof(PrivateNicknameRecord)))) ||
        !back_users(users, head.users.slot_extent, head.users.active_name_bank, head.users.name_used))
        return false;
    // Slots the live stores held past the saved extents (a startup shell applied first) are emptied.
    const u32 live_guilds = extent(state.guilds, state.guild_capacity);
    if (live_guilds > head.guild_extent)
        clear_bytes(state.guilds + head.guild_extent, (live_guilds - head.guild_extent) * u32{sizeof(GuildRecord)});
    u32 live_channels = 0;
    for (u32 i = 0; i < state.channel_count; ++i)
        live_channels = maximum<u32>(live_channels, state.channel_order[i] + 1u);
    if (live_channels > head.channel_extent)
        clear_bytes(state.channels + head.channel_extent,
                    (live_channels - head.channel_extent) * u32{sizeof(ChannelRecord)});
    if (users.slot_extent > head.users.slot_extent)
        clear_bytes(users.records + head.users.slot_extent,
                    (users.slot_extent - head.users.slot_extent) * u32{sizeof(UserRecord)});
    for (u32 i = 1; i < kModelStoreSections; ++i)
        if (regions[i].bytes)
            copy_bytes(regions[i].data, account_image_section(image, i).data, regions[i].bytes);
    adopt(&state, saved);
    if (reads) adopt(reads, head.reads);
    if (conversations) adopt(conversations, head.conversations);
    adopt(&users, head.users);
    read_appearance(account_image_section(image, kModelAppearanceSection), &users.appearance);
    *session = head.session;
    return true;
}

ConstSlice<RelationshipRecord> account_model_relationships(const AccountImage& image) noexcept {
    if (image.section_count != kModelSections || image.sizes[0] != sizeof(ModelHead)) return {};
    const auto& head = *reinterpret_cast<const ModelHead*>(account_image_section(image, 0).data);
    const Slice<u8> records = account_image_section(image, kModelStoreSections);
    return records.count == head.relationship_count * u64{sizeof(RelationshipRecord)}
               ? ConstSlice<RelationshipRecord>{reinterpret_cast<const RelationshipRecord*>(records.data),
                                                head.relationship_count}
               : ConstSlice<RelationshipRecord>{};
}

ConstSlice<PrivatePreview> account_model_previews(const AccountImage& image) noexcept {
    if (image.section_count != kModelSections || image.sizes[0] != sizeof(ModelHead)) return {};
    const auto& head = *reinterpret_cast<const ModelHead*>(account_image_section(image, 0).data);
    const Slice<u8> records = account_image_section(image, kModelPreviewSection);
    return records.count == head.preview_count * u64{sizeof(PrivatePreview)}
               ? ConstSlice<PrivatePreview>{reinterpret_cast<const PrivatePreview*>(records.data), head.preview_count}
               : ConstSlice<PrivatePreview>{};
}

ConstSlice<u8> account_model_notifications(const AccountImage& image) noexcept {
    if (image.section_count != kModelSections || image.sizes[0] != sizeof(ModelHead)) return {};
    const auto& head = *reinterpret_cast<const ModelHead*>(account_image_section(image, 0).data);
    const Slice<u8> bytes = account_image_section(image, kModelNotificationSection);
    return bytes.count == head.notification_bytes ? ConstSlice<u8>{bytes.data, bytes.count} : ConstSlice<u8>{};
}

namespace {

struct PagesHead {
    MessageSnapshotEntry entries[kMessageSnapshotCacheEntries];
    u64 tick;
    u32 used;
    u8 page;
};

}

u64 account_pages_layout() noexcept {
    // The pages hold decoded messages: a change in what the decoder keeps in a record of the same size needs a new
    // constant too. 2: Checkpoint cards keep their version and stats (an older page shows them as 2025 cards without
    // stats).
    constexpr u64 kRecords = 2;
    return kRecords << 56 ^ u64{sizeof(PagesHead)} << 32 ^ u64{sizeof(MessageSnapshotRow)} << 16 ^
           kMessageSnapshotCacheBudgetBytes;
}

bool account_pages_capture(const MessageSnapshotCache& cache, u8 page, AccountImage* image) noexcept {
    const u32 sizes[2] = {sizeof(PagesHead), cache.pool.base ? cache.used : 0};
    if (!account_image_layout(image, {sizes, 2})) return false;
    PagesHead head;
    clear_bytes(&head, sizeof(head));
    copy_bytes(head.entries, cache.entries, sizeof(cache.entries));
    head.tick = cache.tick;
    head.used = sizes[1];
    head.page = page;
    copy_bytes(account_image_section(*image, 0).data, &head, sizeof(head));
    if (sizes[1]) copy_bytes(account_image_section(*image, 1).data, cache.pool.base, sizes[1]);
    return true;
}

bool account_pages_restore(const AccountImage& image, MessageSnapshotCache* cache, u8* page) noexcept {
    message_snapshot_cache_release(cache);
    if (image.section_count != 2 || image.sizes[0] != sizeof(PagesHead)) return false;
    PagesHead head;
    copy_bytes(&head, account_image_section(image, 0).data, sizeof(head));
    bool valid = head.used == image.sizes[1] && head.used <= cache->budget;
    for (const MessageSnapshotEntry& entry : head.entries)
        valid = valid && (!entry.occupied || (entry.offset <= head.used && entry.bytes <= head.used - entry.offset));
    if (!valid || (head.used && (!arena_initialize(&cache->pool, cache->budget, 0, 64 * 1024, ArenaTag::messages) ||
                                 !arena_allocate(&cache->pool, head.used, 1)))) {
        message_snapshot_cache_release(cache);
        return false;
    }
    if (head.used) copy_bytes(cache->pool.base, account_image_section(image, 1).data, head.used);
    copy_bytes(cache->entries, head.entries, sizeof(head.entries));
    cache->tick = head.tick;
    cache->used = head.used;
    *page = head.page;
    return true;
}

}
