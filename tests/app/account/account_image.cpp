#include "maicord/app/account/account_image.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/protocol/gateway/commands.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "../../support/test_check.hpp"
#include "../../support/test_user_bank.hpp"
#include "maicord/core/win32_kernel.hpp"
#if !defined(_WIN32)
#include "../../support/win32_test_compat.hpp"
#endif

namespace maicord {
namespace account_image_test {
namespace {

constexpr u64 kProfile = 0x5EED00000002ull, kNow = 1'800'000'000'000ull, kDay = 24ull * 60 * 60 * 1000;
constexpr u64 kLayout = 0xA11CE;

struct Source {
    ChatStateStore state;
    GuildRecord guilds[8];
    ChannelRecord channels[32];
    u16 guild_order[8], channel_order[32];
    u8 names[8192];
    RoleRecord roles[8];
    PermissionOverwriteRecord overwrites[8];
    CustomEmojiRecord emojis[8];
    u64 emoji_roles[8];
    ReadStateStore reads;
    // A read state store holds an unmatched entry for every channel slot.
    ReadStateEntry pending[32];
    PrivateChannelStore conversations;
    UserStore users;
    TestUserBank<32, 8192> user_bank;
    RelationshipRecord relationship_records[2];
    RelationshipStore relationships;
    PrivatePreviewStore previews;
};

// The stores as the account UI runtime binds them: reserved address space that the stores' own backing commits
// (chat-state callback, stable storage banks, owned arenas and user store).
struct Demand {
    ChatStateStore state;
    GuildRecord guilds[8];
    u16 guild_order[8];
    ChannelRecord* channels;
    u16* channel_order;
    u8* names;
    u32 channel_slots, name_bytes[2], commits;
    StableStorage role_bank, overwrite_bank, read_bank;
    CustomEmojiRecord emojis[8];
    u64 emoji_roles[8];
    ReadStateStore reads;
    PrivateChannelStore conversations;
    UserStore users;
};
// A model is restored only into stores of its own name bank sizes (names are bank offsets): the source's.
constexpr u32 kDemandChannels = 4096, kDemandNames = 8192;

bool commit(void* context, ChatStateBacking backing, u32 bank, u32 required) noexcept {
    auto& d = *static_cast<Demand*>(context);
    ++d.commits;
    if (backing == ChatStateBacking::channels) {
        if (required > kDemandChannels) return false;
        d.channel_slots = maximum(d.channel_slots, required);
        return pages_commit_at(d.channels, usize{required} * sizeof(ChannelRecord)) &&
               pages_commit_at(d.channel_order, usize{required} * 2);
    }
    if (backing == ChatStateBacking::names) {
        d.name_bytes[bank] = maximum(d.name_bytes[bank], required);
        return bank < 2 && required <= kDemandNames / 2 && pages_commit_at(d.names + bank * (kDemandNames / 2), required);
    }
    return true;
}

bool initialize(Source& s) noexcept {
    clear_bytes(&s, sizeof(s));
    const bool ok =
        chat_state_store_initialize(&s.state, {s.guilds, 8}, {s.guild_order, 8}, {s.channels, 32},
                                    {s.channel_order, 32}, {s.names, sizeof(s.names)}) &&
        chat_state_store_bind_permissions(&s.state, {s.roles, 8}, {s.overwrites, 8}) &&
        chat_state_store_bind_emojis_sparse(&s.state, {s.emojis, 8}, {s.emoji_roles, 8}) &&
        read_state_initialize(&s.reads, {s.pending, 32}) && read_state_bind(&s.state, &s.reads) &&
        private_channel_store_initialize_owned(&s.conversations, 8, 32) && s.user_bank.init(&s.users);
    s.state.private_channels = &s.conversations;
    return ok;
}

bool initialize(Demand& d) noexcept {
    clear_bytes(&d, sizeof(d));
    d.channels = static_cast<ChannelRecord*>(pages_reserve(kDemandChannels * sizeof(ChannelRecord)));
    d.channel_order = static_cast<u16*>(pages_reserve(kDemandChannels * 2));
    d.names = static_cast<u8*>(pages_reserve(kDemandNames));
    const bool ok =
        d.channels && d.channel_order && d.names &&
        chat_state_store_initialize(&d.state, {d.guilds, 8}, {d.guild_order, 8}, {d.channels, kDemandChannels},
                                    {d.channel_order, kDemandChannels}, {d.names, kDemandNames}, true) &&
        chat_state_store_bind_backing(&d.state, commit, &d) &&
        stable_storage_initialize(&d.role_bank, 64, 0, sizeof(RoleRecord), true) &&
        stable_storage_initialize(&d.overwrite_bank, 64, 0, sizeof(PermissionOverwriteRecord), true) &&
        stable_storage_initialize(&d.read_bank, kDemandChannels, 0, sizeof(ReadStateEntry)) &&
        read_state_initialize(&d.reads, {stable_storage_data<ReadStateEntry>(d.read_bank), kDemandChannels},
                              &d.read_bank) &&
        read_state_bind(&d.state, &d.reads) &&
        chat_state_store_bind_emojis_sparse(&d.state, {d.emojis, 8}, {d.emoji_roles, 8}) &&
        private_channel_store_initialize_owned(&d.conversations, 64, 256) &&
        user_store_initialize_owned(&d.users, 1024, 4096);
    if (ok)
        chat_state_store_bind_permissions_reserved(&d.state, {stable_storage_data<RoleRecord>(d.role_bank), 64},
                                                   {stable_storage_data<PermissionOverwriteRecord>(d.overwrite_bank), 64},
                                                   &d.role_bank, &d.overwrite_bank);
    d.state.private_channels = &d.conversations;
    return ok;
}

void release(Source& s) noexcept {
    private_channel_store_release(&s.conversations);
    user_appearance_release(&s.users.appearance);
    private_preview_store_release(&s.previews);
}

void release(Demand& d) noexcept {
    private_channel_store_release(&d.conversations);
    user_store_release(&d.users);
    stable_storage_release(&d.role_bank);
    stable_storage_release(&d.overwrite_bank);
    stable_storage_release(&d.read_bank);
    if (d.channels) pages_release(d.channels);
    if (d.channel_order) pages_release(d.channel_order);
    if (d.names) pages_release(d.names);
}

bool channel(ChatStateStore& state, u64 id, u64 guild, u8 type, u64 parent, Utf8View name) noexcept {
    ChannelInput input{id, guild, parent, name, static_cast<u32>(id % 7), 0, type};
    input.last_message_id = id * 1000;
    input.last_message_known = input.name_known = true;
    return chat_state_store_upsert_channel(&state, input).ok() &&
           chat_state_store_restore_channel(&state, id, kPermissionViewChannel | kPermissionReadMessageHistory, 0);
}

// A friend with a nickname and its presence, then an incoming request, sorted by user as the store keeps them.
bool relationships(Source& s) noexcept {
    RelationshipRecord& friend_ = s.relationship_records[0];
    friend_.user_id = 5;
    friend_.type = RelationshipType::friend_;
    friend_.presence = RelationshipPresence::online;
    friend_.nickname_bytes = 4;
    copy_bytes(friend_.nickname, "Fivy", 4);
    s.relationship_records[1].user_id = 6;
    s.relationship_records[1].type = RelationshipType::incoming;
    s.relationships = {{s.relationship_records, 2}, 2, 1};
    return true;
}

// A friend's look: a server tag, a name style and a custom status line (presence, which the image does not keep).
bool appearance(Source& s) noexcept {
    UserAppearance look{};
    look.user_id = 5;
    look.fields = appearance_guild_tag | appearance_name | appearance_activity | appearance_custom_status;
    look.primary_enabled = true;
    look.primary_guild_id = 20;
    copy_bytes(look.primary_tag.data, "WUBE", 4);
    look.primary_tag.bytes = 4;
    copy_bytes(look.primary_badge.data, "0123456789abcdef0123456789abcdef", 32);
    look.primary_badge.bytes = 32;
    look.name.font_id = 3;
    look.name.color_count = 1;
    look.name.colors[0] = 0xFF00FF;
    copy_bytes(look.activity.data, "away", 4);
    look.activity.bytes = 4;
    return user_appearance_upsert(&s.users.appearance, look);
}

bool previews(Source& s) noexcept {
    PrivatePreviewInput text{};
    text.channel_id = 300;
    text.message_id = 300'500;
    text.author_id = 5;
    text.content = utf8_literal("see you soon");
    PrivatePreviewInput images{};
    images.channel_id = 310;
    images.message_id = 310'500;
    images.author_id = 1;
    images.attachments = 2;
    images.attachment_media = private_preview_image;
    return private_preview_store_note(&s.previews, text) && private_preview_store_note(&s.previews, images);
}

bool populate(Source& s) noexcept {
    ChatStateStore& state = s.state;
    state.self_user_id = 1;
    GuildInput alpha{20, utf8_literal("Alpha"), GuildMutationKind::create, 9};
    alpha.icon_hash = utf8_literal("0123456789abcdef0123456789abcdef");
    alpha.icon_known = true;
    const CustomEmojiInput emoji{77, utf8_literal("wave"), {}, 0, custom_emoji_available, 0};
    PrivateChannelInput dm{};
    dm.id = 300;
    const u64 recipients[] = {5};
    dm.recipients = {recipients, 1};
    dm.recipients_known = true;
    return chat_state_store_upsert_guild(&state, alpha).ok() &&
           chat_state_store_upsert_guild(&state, {21, utf8_literal("Beta"), GuildMutationKind::create, 9}).ok() &&
           chat_state_store_upsert_role(&state, {20, 20, kPermissionViewChannel, utf8_literal("everyone")}) &&
           chat_state_store_upsert_role(&state, {25, 20, kPermissionViewChannel, utf8_literal("Moderators"), 3}) &&
           chat_state_store_replace_guild_emojis(&state, 20, {&emoji, 1}) &&
           channel(state, 200, 20, 4, 0, utf8_literal("Text")) &&
           channel(state, 201, 20, 0, 200, utf8_literal("general")) &&
           channel(state, 202, 20, 0, 200, utf8_literal("rules")) &&
           channel(state, 211, 21, 0, 0, utf8_literal("lobby")) &&
           private_channel_store_prepare(&s.conversations, dm) && channel(state, 300, 0, 1, 0, {}) &&
           private_channel_store_replace(&s.conversations, dm) &&
           read_state_upsert(&state, {999, 50, 2, 0, 0, read_state_cursor | read_state_mentions, {}}, 7) &&
           user_store_upsert(&s.users, 1, utf8_literal("Self"), utf8_literal("self")).ok() &&
           user_store_upsert(&s.users, 5, utf8_literal("Five"), utf8_literal("five")).ok() &&
           user_store_upsert(&s.users, 6, utf8_literal("Six"), utf8_literal("six")).ok() &&
           user_store_set_client_status(&s.users, 5, 0x01) && relationships(s) && appearance(s) && previews(s) &&
           chat_state_store_select_channel(&state, 201).ok();
}

bool temporary_path(wchar_t (&path)[kAccountProfileMaximumPathCharacters]) noexcept {
    const DWORD length = GetTempPathW(kAccountProfileMaximumPathCharacters, path);
    constexpr wchar_t name[] = L"maicord-account-image-test.shell";
    if (!length || length + sizeof(name) / sizeof(wchar_t) > kAccountProfileMaximumPathCharacters)
        return false;
    copy_bytes(path + length, name, sizeof(name));
    return true;
}

bool same_sections(const AccountImage& left, const AccountImage& right) noexcept {
    bool same = left.section_count == right.section_count;
    for (u32 i = 1; same && i < left.section_count; ++i)
        same = left.sizes[i] == right.sizes[i] &&
               bytes_equal(account_image_section(left, i).data, account_image_section(right, i).data, left.sizes[i]);
    return same;
}

bool same_view(const Source& source, const Demand& target) noexcept {
    const ChatStateStore& a = source.state;
    const ChatStateStore& b = target.state;
    const GuildRecord* alpha = chat_state_store_find_guild(b, 20);
    const ChannelRecord* general = chat_state_store_find_channel(b, 201);
    const RoleRecord* moderators = chat_state_store_find_role(b, 20, 25);
    const ChannelRecord* dm = chat_state_store_find_channel(b, 300);
    const UserRecord* five = user_store_find(target.users, 5);
    const ReadStateEntry* unmatched = read_state_pending(target.reads, 999);
    return alpha && utf8_equal(chat_state_store_guild_name(b, *alpha), utf8_literal("Alpha")) &&
           utf8_equal(chat_state_store_guild_icon_hash(*alpha), utf8_literal("0123456789abcdef0123456789abcdef")) &&
           general && utf8_equal(chat_state_store_channel_name(b, *general), utf8_literal("general")) &&
           general->parent_id == 200 && general->last_message_id == 201'000 &&
           general->effective_permissions == chat_state_store_find_channel(a, 201)->effective_permissions &&
           moderators && utf8_equal(chat_state_store_role_name(b, *moderators), utf8_literal("Moderators")) &&
           chat_state_store_find_emoji(b, 77) && dm && private_channel_store_find(target.conversations, 300) &&
           private_channel_store_recipients(target.conversations, *private_channel_store_find(target.conversations, 300))
                   .count == 1 &&
           five && utf8_equal(user_store_name(target.users, *five), utf8_literal("Five")) && unmatched &&
           unmatched->mention_count == 2 && target.reads.version == 7 && b.selected_guild_id == 20 &&
           b.selected_channel_id == 201 && b.guild_count == a.guild_count && b.channel_count == a.channel_count &&
           target.users.count == source.users.count;
}

void format(const wchar_t* path, const StartupShellKey& key) noexcept {
    AccountImage image{};
    const u32 sizes[] = {5, 0, 3000};
    check(account_image_layout(&image, {sizes, 3}) && image.section_count == 3 &&
              account_image_section(image, 1).count == 0 && account_image_section(image, 2).count == 3000,
          "account image: sections are laid out after the header");
    for (u32 i = 0; i < 3000; ++i) account_image_section(image, 2).data[i] = static_cast<u8>(i * 7);
    copy_bytes(account_image_section(image, 0).data, "hello", 5);
    const bool saved = account_image_save(path, &image, key, AccountImageKind::icons, kLayout, kNow);
    bool sealed = saved && !bytes_equal(account_image_section(image, 0).data, "hello", 5);
    account_image_release(&image);
    check(sealed, "account image: the sections are sealed in place and written");
    AccountImage loaded{};
    bool same = account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow + 1000, key, &loaded) ==
                    AccountImageError::none &&
                bytes_equal(account_image_section(loaded, 0).data, "hello", 5) &&
                account_image_section(loaded, 2).count == 3000 && byte_load_le64(loaded.data + 32) == kNow;
    for (u32 i = 0; same && i < 3000; ++i)
        same = account_image_section(loaded, 2).data[i] == static_cast<u8>(i * 7);
    account_image_release(&loaded);
    check(same, "account image: an image opens in place to its plaintext");
    check(account_image_load(path, AccountImageKind::model, kProfile, kLayout, kNow, key, &loaded) ==
                  AccountImageError::format &&
              account_image_load(path, AccountImageKind::icons, kProfile + 1, kLayout, kNow, key, &loaded) ==
                  AccountImageError::account &&
              account_image_load(path, AccountImageKind::icons, kProfile, kLayout + 1, kNow, key, &loaded) ==
                  AccountImageError::layout &&
              account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow + 8 * kDay, key, &loaded) ==
                  AccountImageError::expired &&
              !loaded.data,
          "account image: another kind, account, layout or an expired image does not open");
    StartupShellKey foreign{};
    check(startup_shell_key_create(&foreign, kProfile) &&
              account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow, foreign, &loaded) ==
                  AccountImageError::tamper,
          "account image: another key does not open it");
    startup_shell_key_release(&foreign);
    const FileHandle file = file_open(path, {FileAccess::read_write, FileCreate::existing, 0, 0});
    u8 bytes[256]{};
    u32 count = 0;
    const bool flipped = file != INVALID_HANDLE_VALUE && file_read(file, bytes, sizeof(bytes), &count) &&
                         count > 200 && file_seek(file, 180) && (bytes[180] ^= 1, file_write(file, bytes + 180, 1, &count));
    if (file != INVALID_HANDLE_VALUE) file_close(file);
    check(flipped && account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow, key, &loaded) ==
                         AccountImageError::tamper && !loaded.data,
          "account image: an altered image does not open");
    // A write a power loss cut (the save does not wait on the device): a short or an empty file does not open.
    bool torn = true;
    constexpr u32 kKept[] = {200, 0};
    for (const u32 kept : kKept) {
        // A new file: Windows refuses CREATE_ALWAYS over the hidden file the save left.
        file_remove(path);
        const FileHandle cut = file_open(path, {FileAccess::write, FileCreate::create_new, 0, 0});
        u32 written = 0;
        torn = torn && cut != INVALID_HANDLE_VALUE && (!kept || file_write(cut, bytes, kept, &written));
        if (cut != INVALID_HANDLE_VALUE) file_close(cut);
        torn = torn && account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow, key, &loaded) ==
                           AccountImageError::format &&
               !loaded.data;
    }
    check(torn, "account image: a cut file does not open");
    file_remove(path);
    check(account_image_load(path, AccountImageKind::icons, kProfile, kLayout, kNow, key, &loaded) ==
              AccountImageError::absent,
          "account image: a missing file opens as absent");
}

// The notifications owner's settings, as it writes them for the model (application_notifications_image): bytes the
// model keeps whole.
constexpr u8 kNotificationBytes[]{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
u32 notification_image(u8* output) noexcept {
    if (output) copy_bytes(output, kNotificationBytes, sizeof(kNotificationBytes));
    return sizeof(kNotificationBytes);
}

void model(const wchar_t* path, const StartupShellKey& key) noexcept {
    auto* source = static_cast<Source*>(pages_allocate(sizeof(Source)));
    auto* target = static_cast<Demand*>(pages_allocate(sizeof(Demand)));
    auto* fresh = static_cast<Demand*>(pages_allocate(sizeof(Demand)));
    if (!source || !target || !fresh) {
        check(false, "account model: fixture allocates");
        return;
    }
    check(initialize(*source) && populate(*source) && initialize(*target) && initialize(*fresh),
          "account model: a synthetic session populates");
    AccountModelSession session{};
    copy_bytes(session.resume.session_id, "abc123", 6);
    copy_bytes(session.resume.resume_url, "wss://gateway.example", 21);
    session.resume.session_id_bytes = 6;
    session.resume.resume_url_bytes = 21;
    session.resume.sequence = 4242;
    session.resume.valid = true;
    session.sequence_unix_ms = kNow;
    session.self_status = static_cast<u8>(static_cast<u8>(GatewayUserStatus::dnd) + 1);
    AccountImage captured{};
    check(account_model_capture({&source->state, &source->users, &source->relationships, &source->previews,
                                 notification_image},
                                session, &captured) &&
              account_image_save(path, &captured, key, AccountImageKind::model, account_model_layout(), kNow),
          "account model: the stores are captured and sealed");
    account_image_release(&captured);
    check(account_model_capture({&source->state, &source->users, &source->relationships, &source->previews,
                                 notification_image},
                                session, &captured),
          "account model: a second capture of the same stores");

    // Read into a store set bound as the runtime binds it: its own backing commits what the counts need.
    AccountImage loaded{};
    AccountModelSession restored{};
    check(account_image_load(path, AccountImageKind::model, kProfile, account_model_layout(), kNow, key, &loaded) ==
                  AccountImageError::none &&
              account_model_restore(loaded, {&target->state, &target->users}, &restored) && target->commits &&
              target->channel_slots >= 5 && target->role_bank.capacity >= 2 && target->users.committed >= 3,
          "account model: an opened model restores through the stores' own backing");
    // A RESUME replays only what changed since the image: the friends list and the people's platform status come
    // from the image (the relationships for the friends store, the status on each user record).
    RelationshipRecord kept_records[2]{};
    const ConstSlice<RelationshipRecord> kept = account_model_relationships(loaded);
    if (kept.count == 2) copy_bytes(kept_records, kept.data, sizeof(kept_records));
    check(kept.count == 2 && bytes_equal(kept_records, source->relationship_records, sizeof(kept_records)) &&
              kept_records[0].presence == RelationshipPresence::online &&
              user_store_client_status(target->users, 5) == 0x01 && !user_store_client_status(target->users, 6),
          "account model: the friends list with its presences and each user's platform status come back");
    // Home's rows show each peer's server tag and name style before any READY; the activity line is presence.
    const UserAppearanceRecord* look = user_appearance_find(target->users.appearance, 5);
    check(look && look->primary_enabled && look->primary_guild_id == 20 &&
              utf8_equal(look->primary_tag.view(), utf8_literal("WUBE")) && look->primary_badge.bytes == 32 &&
              look->name.font_id == 3 && look->name.color_count == 1 && look->name.colors[0] == 0xFF00FF &&
              !(look->fields & (appearance_activity | appearance_custom_status)) && !look->activity.bytes &&
              !user_appearance_find(target->users.appearance, 6),
          "account model: each user's server tag and name style come back, without the activity line");
    // A resumed start draws each conversation's last message in its first frame: the previews come back whole.
    const ConstSlice<PrivatePreview> saved_previews = account_model_previews(loaded);
    PrivatePreviewStore kept_previews{};
    const PrivatePreview* dm = nullptr;
    check(saved_previews.count == 2 &&
              bytes_equal(saved_previews.data, source->previews.records, 2 * sizeof(PrivatePreview)) &&
              private_preview_store_restore(&kept_previews, saved_previews) &&
              (dm = private_preview_store_find(kept_previews, 300)) && dm->author_id == 5 &&
              dm->message_id == 300'500 && utf8_equal({dm->text, dm->text_bytes}, utf8_literal("see you soon")) &&
              private_preview_store_find(kept_previews, 310)->kind == PrivatePreviewKind::images,
          "account model: each conversation's last-message preview comes back");
    // A RESUME brings no READY: the notifications owner's settings come back as it wrote them.
    const ConstSlice<u8> notifications = account_model_notifications(loaded);
    check(notifications.count == sizeof(kNotificationBytes) &&
              bytes_equal(notifications.data, kNotificationBytes, sizeof(kNotificationBytes)),
          "account model: the notification settings come back whole");
    account_image_release(&loaded);
    check(same_view(*source, *target), "account model: the restored stores show what the captured ones showed");
    AccountImage again{};
    const RelationshipStore kept_store{{kept_records, 2}, 2, 1};
    check(account_model_capture({&target->state, &target->users, &kept_store, &kept_previews, notification_image},
                                restored, &again) &&
              same_sections(captured, again),
          "account model: the restored stores hold the captured records byte for byte");
    account_image_release(&again);
    private_preview_store_release(&kept_previews);
    check(restored.resume.valid && restored.resume.sequence == 4242 && restored.resume.session_id_bytes == 6 &&
              bytes_equal(restored.resume.session_id, "abc123", 6) && restored.resume.resume_url_bytes == 21 &&
              restored.sequence_unix_ms == kNow &&
              restored.self_status == static_cast<u8>(static_cast<u8>(GatewayUserStatus::dnd) + 1),
          "account model: the session, its sequence and the status it published come back");
    // RESUME or IDENTIFY: the image's session resumes while its sequence is under 180 s old.
    AccountModelSession closed = restored;
    closed.resume.valid = false;
    check(account_model_resumable(restored, kNow + 179'999) && !account_model_resumable(restored, kNow + 180'000) &&
              !account_model_resumable(restored, kNow - 1) && !account_model_resumable(closed, kNow + 1),
          "account model: RESUME within 180 s of the image's sequence, IDENTIFY after it or without a session");
    check(channel(target->state, 212, 21, 0, 0, utf8_literal("new")) &&
              chat_state_store_find_channel(target->state, 212) && chat_state_store_find_channel(target->state, 201) &&
              user_store_upsert(&target->users, 7, utf8_literal("Seven"), utf8_literal("seven")).ok() &&
              user_store_find(target->users, 5),
          "account model: the restored stores accept further changes");

    Demand& small = *fresh;
    small.state.guild_capacity = 1;
    AccountModelSession unused{};
    check(!account_model_restore(captured, {&small.state, &small.users}, &unused) && !small.state.guild_count &&
              !small.users.count,
          "account model: a model that does not fit leaves the stores empty");
    account_image_release(&captured);
    file_remove(path);
    release(*source);
    release(*target);
    release(*fresh);
    pages_release(source);
    pages_release(target);
    pages_release(fresh);
}

} // namespace
} // namespace account_image_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_image_test_entry() noexcept {
    using namespace maicord;
    using namespace maicord::account_image_test;
    wchar_t shell[kAccountProfileMaximumPathCharacters];
    wchar_t path[kAccountProfileMaximumPathCharacters];
    StartupShellKey key{};
    const bool ready = temporary_path(shell) && account_image_path(shell, AccountImageKind::model, path) &&
                       startup_shell_key_create(&key, kProfile);
    check(ready, "account image: the key and a path beside the shell");
    if (ready) {
        format(path, key);
        model(path, key);
    }
    startup_shell_key_release(&key);
    test_process_exit(g_failures ? 1 : 0);
}
