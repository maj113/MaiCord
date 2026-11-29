#include "settings/emoji_preferences.hpp"
#include "../../../support/model_store_fixtures.hpp"
#include "shell/state.hpp"
#include "chat/messages/history.hpp"
#include "chat/messages/send.hpp"
#include "chat/messages/edit.hpp"
#include "chat/messages/mutation_notice.hpp"
#include "chat/search/search.hpp"
#include "chat/composer/commands.hpp"
#include "chat/threads/actions.hpp"
#include "chat/composer/reply_draft.hpp"
#include "maicord/core/memory.hpp"
#include "../../../support/application_action_captcha_stubs.hpp"
#include "../../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "../../../support/released_memory.hpp"
#include "../../../support/long_message_page.hpp"
#include "../../../support/log_capture.hpp"

namespace maicord::history_decode_storage_test {
using namespace app_detail;
u32 failures, refreshes, history_pumps;
u32 slowmode_starts;
u64 slowmode_channel;
// The last server slowmode cooldown the send path started.
u64 cooldown_channel, cooldown_ms;
u32 notice_begins, notice_failures, notice_successes;
u64 notice_channel, notice_message;
bool notice_failed_before_reset;
void check(bool valid, const char* name) noexcept {
    test_check(&failures, valid, name);
}
void measurement(const char* name, usize value) noexcept {
    test_write_metric(name, value);
}
bool vm(const void* address, DWORD expected) noexcept {
    Win32MemoryInformation info{};
    return address && VirtualQuery(address, info.native(), sizeof(info)) == sizeof(info) && info.State == expected;
}
bool zero(const void* address, usize bytes) noexcept {
    const auto* data = static_cast<const u8*>(address);
    for (usize i = 0; i < bytes; ++i) if (data[i]) return false;
    return true;
}
template <typename T> bool same(const T& left, const T& right) noexcept {
    return bytes_equal(&left, &right, sizeof(T));
}
template <typename T> bool same_slice(Slice<T> left, Slice<T> right) noexcept {
    return left.data == right.data && left.count == right.count;
}
bool same_scratch(const MessageHistoryDecodeScratch& left, const MessageHistoryDecodeScratch& right) noexcept {
    return same_slice(left.page_structurals, right.page_structurals) &&
        same_slice(left.content, right.content) && same_slice(left.messages, right.messages) &&
        same_slice(left.mention_users, right.mention_users) &&
        same_slice(left.rich.member_roles, right.rich.member_roles) &&
        same_slice(left.rich.reactions, right.rich.reactions) &&
        same_slice(left.rich.attachments, right.rich.attachments) &&
        same_slice(left.rich.embeds, right.rich.embeds) &&
        same_slice(left.rich.embed_fields, right.rich.embed_fields) &&
        same_slice(left.rich.stickers, right.rich.stickers) &&
        same_slice(left.rich.components, right.rich.components) &&
        same_slice(left.rich.snapshot.attachments, right.rich.snapshot.attachments) &&
        same_slice(left.rich.snapshot.embeds, right.rich.snapshot.embeds) &&
        same_slice(left.rich.snapshot.embed_fields, right.rich.snapshot.embed_fields) &&
        same_slice(left.rich.snapshot.stickers, right.rich.snapshot.stickers) &&
        same_slice(left.rich.snapshot.components, right.rich.snapshot.components) &&
        same_slice(left.rich.snapshot.mention_users, right.rich.snapshot.mention_users) &&
        left.maximum_depth == right.maximum_depth;
}
struct Fixture {
    MessageRecord records[4]; u32 order[4], heights[4]; u64 fenwick[4];
    u8 text[4096], draft_text[256], request_text[kMessageComposerMaximumBytes], rich_text[16384];
    char composer_text[256]; MessageDraftRecord drafts[2];
    MessageRichRecord rich_records[8]; u16 rich_order[4];
    RoleRecord roles[2];
    PermissionOverwriteRecord overwrites[2];
    u8 account_sentinel;
} fixture{};

// This fails the real VirtualAlloc commit of a decode pool: mapped pages
// cannot be committed as a private reservation. It is an injected allocator
// rejection, not a claim to reproduce system-wide out-of-memory pressure.
struct CommitFailure {
    HistoryDecodeStorage& storage; u8* original; HANDLE mapping; u8* view;
    explicit CommitFailure(HistoryDecodeStorage& owner) noexcept : storage(owner), original(owner.base),
        mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READONLY, 0, kHistoryDecodeReservedBytes, nullptr)),
        view(mapping ? static_cast<u8*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, kHistoryDecodeReservedBytes)) : nullptr) {
        if (view) storage.base = view;
    }
    ~CommitFailure() noexcept {
        storage.base = original;
        if (view) UnmapViewOfFile(view);
        if (mapping) CloseHandle(mapping);
    }
    bool ready() const noexcept { return view != nullptr; }
};
usize committed_bytes(const HistoryDecodeStorage& storage) noexcept {
    usize total = 0;
    for (const u32 bytes : storage.committed) total += bytes;
    return total;
}
u32 committed_pools(const HistoryDecodeStorage& storage) noexcept {
    u32 pools = 0;
    for (const u32 bytes : storage.committed) pools += bytes != 0;
    return pools;
}
u8* pool_base(const HistoryDecodeStorage& storage, HistoryDecodePool pool) noexcept {
    return storage.base + history_decode_pool_offset(static_cast<u32>(pool));
}

bool reset_models(AccountUiRuntime& ui) noexcept {
    slowmode_starts = 0; slowmode_channel = 0; cooldown_channel = 0; cooldown_ms = 0;
    auto& view = g_app.message_view;
    g_app.message_pump = {};
    if (!message_store_initialize(&view.store, {fixture.records, 4}, {fixture.order, 4},
            {fixture.text, sizeof(fixture.text)}) ||
        !ui_variable_list_initialize(&view.list, {fixture.heights, 4}, {fixture.fenwick, 4}, 0, 100) ||
        !message_timeline_initialize(&view.timeline, &view.store, &view.list, 100, 100, true) ||
        !message_rich_store_initialize(&ui.message_rich_store, {fixture.rich_records, 8},
            {fixture.rich_order, 4}, {fixture.rich_text, sizeof(fixture.rich_text)}) ||
        !message_timeline_bind_rich_store(&view.timeline, &ui.message_rich_store) ||
        !chat_state_store_initialize(&ui.chat_state, {ui.guild_record_storage, kChatStateGuildCapacity},
            {ui.guild_order_storage, kChatStateGuildCapacity}, {ui.channel_record_storage, kChatStateChannelCapacity},
            {ui.channel_order_storage, kChatStateChannelCapacity}, {ui.chat_state_name_storage, kChatStateNameBytes}) ||
        !user_store_initialize_owned(&ui.user_store, kUserCacheMaximumUsers, kUserNameBankBytes) ||
        !guild_member_store_initialize(&ui.guild_member_store,
            {ui.guild_member_record_storage, kGuildMemberCapacity}, {ui.guild_member_order_storage, kGuildMemberCapacity}) ||
        !message_composer_initialize(&g_app.message_composer, {fixture.composer_text, sizeof(fixture.composer_text)}) ||
        !message_draft_store_initialize(&ui.message_drafts, {fixture.drafts, 2},
            {fixture.draft_text, sizeof(fixture.draft_text)}) ||
        !message_composer_controller_initialize(&ui.message_composer_controller, &g_app.message_composer,
            &ui.message_drafts, &view.timeline, {fixture.request_text, sizeof(fixture.request_text)})) return false;
    message_composer_reset(&g_app.message_composer, 7, false);
    ui.active_channel_id = 7; ui.chat_state.self_user_id = 11;
    g_app.account.instance = &fixture.account_sentinel;
    g_app.account.status.running = true;
    g_app.account.status.profile_id = 12;
    g_app.account.status.required_action = AccountRequirement::none;
    g_app.account.stop_failed = false;
    g_app.plugin_account_scope_serial = 13;
    g_app.login.visible = false;
    // Rich history includes guild-member roles. Its real observer requires a
    // known guild channel before it can commit the decoded member identities.
    if (!chat_state_store_upsert_guild(&ui.chat_state,
            {8, utf8_literal("Guild"), GuildMutationKind::create, 99}).ok() ||
        !chat_state_store_upsert_channel(&ui.chat_state, {7, 8, 0, utf8_literal("chat"), 0, 0, 0}).ok() ||
        !chat_state_store_bind_permissions(&ui.chat_state, {fixture.roles, 2}, {fixture.overwrites, 2}) ||
        !chat_state_store_upsert_role(&ui.chat_state, {8, 8,
            kPermissionViewChannel | kPermissionReadMessageHistory | kPermissionSendMessages,
            utf8_literal("Everyone")}) ||
        !chat_state_store_set_self_roles(&ui.chat_state, 8, 99, 11, {})) return false;
    chat_state_store_recompute_guild_permissions(&ui.chat_state, 8);
    const auto* channel = chat_state_store_find_channel(ui.chat_state, 7);
    constexpr u32 required = channel_action_view | channel_action_read_history |
        channel_action_send_messages;
    if (!channel || !channel->permissions_resolved || (channel->actions & required) != required) return false;
    g_app.message_pump.timeline = &view.timeline;
    g_app.message_pump.users = &ui.user_store;
    g_app.message_pump.state = &ui.chat_state;
    g_app.message_pump.members = &ui.guild_member_store;
    return true;
}
bool fresh_bank(AccountUiRuntime& ui) noexcept {
    application_history_decode_storage_release(ui);
    return application_history_decode_storage_initialize(ui);
}
bool content(u64 id, Utf8View expected) noexcept {
    const auto found = message_store_find(g_app.message_view.store, id);
    if (!found.ok()) return false;
    const auto actual = message_store_content(g_app.message_view.store, found.handle);
    return actual.bytes == expected.bytes && bytes_equal(actual.data, expected.data, actual.bytes);
}
u64 queue_send(AccountUiRuntime& ui) noexcept {
    message_composer_insert_utf8(&g_app.message_composer, utf8_literal("local"));
    const auto queued = message_composer_controller_queue_send(&ui.message_composer_controller, true, 11,
        1725012296789ull, clock_monotonic_milliseconds());
    if (!queued.ok() || !message_composer_controller_mark_submitted(&ui.message_composer_controller, queued.nonce).ok()) return 0;
    return queued.nonce;
}
constexpr auto rich_page = utf8_literal(
    R"([{"id":"500","channel_id":"7","author":{"id":"21","username":"alpha"},"content":"rich","timestamp":"2024-08-30T14:00:00Z","mentions":[{"id":"22","username":"Beta"}],"member":{"roles":["44","45"]},"reactions":[{"count":2,"count_details":{"normal":2,"burst":0},"me":true,"emoji":{"id":"44","name":"party","animated":true}}],"attachments":[{"id":"70","filename":"clip.mp4","width":0,"height":null,"size":123,"url":"https://cdn.discordapp.com/attachments/7/70/clip.mp4"}],"embeds":[{"title":"Build","type":"rich","thumbnail":{"url":"https://example.com/thumb.png","width":null,"height":0},"fields":[{"name":"Target","value":"Release"}]}],"sticker_items":[{"id":"88","name":"Wave","format_type":2}],"components":[{"type":10,"id":1,"content":"Component"}]}])");
constexpr auto send_body = utf8_literal(
    R"({"id":"900","channel_id":"7","author":{"id":"11","username":"self"},"content":"server","timestamp":"2024-08-30T12:00:00Z","attachments":[{"id":"901","filename":"image.png","size":64,"url":"https://cdn.discordapp.com/attachments/7/901/image.png","width":32,"height":32}]})");
constexpr auto edit_body = utf8_literal(
    R"({"id":"900","channel_id":"7","author":{"id":"11","username":"self"},"content":"edited","timestamp":"2024-08-30T12:00:00Z","edited_timestamp":"2024-08-30T13:00:00Z"})");
constexpr auto second_send_body = utf8_literal(
    R"({"id":"902","channel_id":"7","author":{"id":"11","username":"self"},"content":"second","timestamp":"2024-08-30T14:00:00Z"})");

// The bytes `elements` elements of `pool` commit: whole pages, held to the pool's reservation.
u32 pool_bytes(u32 pool, u32 elements, usize page) noexcept {
    const auto shape = kHistoryDecodePools[pool];
    const usize bytes = minimum(elements, shape.capacity) * usize{shape.element_bytes};
    return static_cast<u32>((bytes + page - 1) & ~(page - 1));
}
template <typename T> bool pool_slice(Slice<T> slice, const HistoryDecodeStorage& owner, HistoryDecodePool pool) noexcept {
    const u32 index = static_cast<u32>(pool);
    const auto shape = kHistoryDecodePools[index];
    return reinterpret_cast<const u8*>(slice.data) == pool_base(owner, pool) && slice.count &&
        slice.count == minimum(shape.capacity, owner.committed[index] / shape.element_bytes);
}
// Every pool holds exactly `bytes(pool)` committed bytes, all zero, and the rest of its reservation stays reserved.
template <typename Bytes> bool pools_committed(const HistoryDecodeStorage& owner, Bytes bytes) noexcept {
    bool valid = true;
    for (u32 pool = 0; pool < kHistoryDecodePoolCount; ++pool) {
        const u32 expected = bytes(pool);
        const u8* start = owner.base + history_decode_pool_offset(pool);
        valid = valid && owner.committed[pool] == expected &&
            (!expected || (vm(start, MEM_COMMIT) && vm(start + expected - 1, MEM_COMMIT) && zero(start, expected))) &&
            (expected == history_decode_pool_bytes(pool) || vm(start + expected, MEM_RESERVE));
    }
    return valid;
}

void storage(AccountUiRuntime& ui, usize page) noexcept {
    const ArenaAccount account = arena_account(ArenaTag::storage);
    const auto accounted = [&](usize committed) noexcept {
        const ArenaAccount now = arena_account(ArenaTag::storage);
        return now.arenas == account.arenas + 1 && now.reserved == account.reserved + kHistoryDecodeReservedBytes &&
            now.committed == account.committed + static_cast<i64>(committed);
    };
    check(application_history_decode_storage_initialize(ui), "history production bank reserve succeeds");
    auto& owner = ui.history_decode_storage; const auto* base = owner.base;
    check(base && vm(base, MEM_RESERVE) && !committed_bytes(owner) && kHistoryDecodeReservedBytes % page == 0 &&
        accounted(0), "history initial actual VM is reserved with zero commitment and counted as storage");
    measurement("MEASURE history_initial_committed_bytes=", committed_bytes(owner));
    check(!application_history_decode_storage_initialize(ui) && owner.base == base,
        "history repeated initialization preserves original reservation");
    MessageHistoryDecodeScratch scratch{}; scratch.maximum_depth = 123;
    const auto unchanged = scratch;
    {
        CommitFailure failure(owner);
        check(failure.ready() && !application_message_decode_scratch(ui, &scratch) && same(scratch, unchanged) &&
            !committed_bytes(owner), "history denied admission preserves output and commits nothing");
    }
    const bool admitted = application_message_decode_scratch(ui, &scratch);
    check(admitted, "history first access without a body admits the base pools");
    if (!admitted) return;
    constexpr u32 roles = static_cast<u32>(HistoryDecodePool::member_roles);
    constexpr u32 last_base = static_cast<u32>(HistoryDecodePool::components);
    // No body bounds every object pool to one element: one page each. Role IDs are strings; their pool commits whole.
    check(pools_committed(owner, [&](u32 pool) noexcept {
            return pool > last_base ? 0u : pool == roles ? history_decode_pool_bytes(pool) : static_cast<u32>(page);
        }) && committed_pools(owner) == 9 && accounted(committed_bytes(owner)),
        "history first access commits one zero page per base pool and the whole member role pool");
    check(pool_slice(scratch.messages, owner, HistoryDecodePool::messages) &&
        pool_slice(scratch.mention_users, owner, HistoryDecodePool::named_users) &&
        pool_slice(scratch.rich.member_roles, owner, HistoryDecodePool::member_roles) &&
        scratch.rich.member_roles.count == kMessageHistoryMemberRoleCapacity &&
        pool_slice(scratch.rich.reactions, owner, HistoryDecodePool::reactions) &&
        pool_slice(scratch.rich.attachments, owner, HistoryDecodePool::attachments) &&
        pool_slice(scratch.rich.embeds, owner, HistoryDecodePool::embeds) &&
        pool_slice(scratch.rich.embed_fields, owner, HistoryDecodePool::embed_fields) &&
        pool_slice(scratch.rich.stickers, owner, HistoryDecodePool::stickers) &&
        pool_slice(scratch.rich.components, owner, HistoryDecodePool::components) &&
        scratch.page_structurals.data == ui.message_history_page_structurals &&
        scratch.content.data == reinterpret_cast<char*>(ui.event_payload_scratch) && scratch.maximum_depth == 64,
        "history all nine typed slices end at their committed elements beside the structural/content unions");
    measurement("MEASURE history_first_committed_bytes=", committed_bytes(owner));
    const auto first = scratch; const usize first_committed = committed_bytes(owner);
    bool repeated = true;
    for (u32 i = 0; i < 100; ++i) repeated = application_message_decode_scratch(ui, &scratch) && repeated;
    check(repeated && same_scratch(first, scratch) && owner.base == base && committed_bytes(owner) == first_committed,
        "history 100 repeat accesses succeed, retain identical slices and perform no extra commit");
    check(!scratch.rich.snapshot.attachments.data && !scratch.rich.snapshot.embeds.data &&
        !scratch.rich.snapshot.mention_users.data && !scratch.rich.poll.answers.data,
        "ordinary history exposes no uncommitted optional snapshot or poll pointers");
    // The rich page holds 13 JSON objects: each object pool commits through 14 elements, never less than before.
    const u32 rich_objects = application_message_body_shape(rich_page).objects;
    check(rich_objects == 13 && application_message_decode_scratch(ui, &scratch, rich_page) &&
        pools_committed(owner, [&](u32 pool) noexcept {
            return pool > last_base ? 0u : pool == roles ? history_decode_pool_bytes(pool)
                                                         : maximum(static_cast<u32>(page), pool_bytes(pool, 14, page));
        }) && pool_slice(scratch.rich.embeds, owner, HistoryDecodePool::embeds) &&
        scratch.rich.embeds.count >= 14 && scratch.messages.data == first.messages.data &&
        accounted(committed_bytes(owner)),
        "history page admission commits each pool through its body's object count at stable addresses");
    measurement("MEASURE history_rich_page_committed_bytes=", committed_bytes(owner));
    const auto forwarded_body = utf8_literal(R"({"message_snapshots":[{"message":{"content":"quote"}}]})");
    const auto before_snapshot = scratch; const usize before_committed = committed_bytes(owner);
    {
        CommitFailure failure(owner);
        check(failure.ready() && !application_message_decode_scratch(ui, &scratch, forwarded_body) &&
            same_scratch(before_snapshot, scratch) && committed_bytes(owner) == before_committed,
            "snapshot denied optional admission preserves output and committed pools");
    }
    check(application_message_decode_scratch(ui, &scratch, forwarded_body),
        "forwarded history admits independent snapshot pools in the existing reservation");
    check(owner.base == base && committed_bytes(owner) == before_committed + 6 * page &&
        scratch.rich.attachments.data == first.rich.attachments.data &&
        pool_slice(scratch.rich.snapshot.attachments, owner, HistoryDecodePool::snapshot_attachments) &&
        pool_slice(scratch.rich.snapshot.embeds, owner, HistoryDecodePool::snapshot_embeds) &&
        pool_slice(scratch.rich.snapshot.embed_fields, owner, HistoryDecodePool::snapshot_embed_fields) &&
        pool_slice(scratch.rich.snapshot.stickers, owner, HistoryDecodePool::snapshot_stickers) &&
        pool_slice(scratch.rich.snapshot.components, owner, HistoryDecodePool::snapshot_components) &&
        pool_slice(scratch.rich.snapshot.mention_users, owner, HistoryDecodePool::snapshot_named_users) &&
        !scratch.rich.poll.answers.data && accounted(committed_bytes(owner)),
        "snapshot pools commit one page each without relocating outer arrays");
    check((application_message_body_shape(utf8_literal(R"({"message_\u0073napshots":[]})")).optional & 2) &&
        !(application_message_body_shape(utf8_literal(R"({"content":"ordinary"})")).optional & 2) &&
        application_message_body_shape(utf8_literal(R"({"a":{"b":"{"}})")).objects == 3,
        "optional admission conservatively includes escaped property names and counts every brace");
    // The scan reads 16 bytes for each step. Each key, the escape and a brace must count at every offset in a
    // step, also between quotes and backslashes that start nothing. The end of the body can cut a key or an escape.
    constexpr Utf8View markers[] = {utf8_literal("\"poll\""), utf8_literal("\"message_snapshots\""),
                                    utf8_literal("\\u"), utf8_literal("{")};
    constexpr u8 marker_optional[] = {1, 2, 3, 0};
    constexpr char filler[] = {'"', 'm', '"', 'p', '\\', 'x'};
    bool every_offset = true;
    for (u32 kind = 0; kind < 4; ++kind)
        for (u32 offset = 0; offset < 40; ++offset) {
            char body[80];
            for (u32 i = 0; i < sizeof(body); ++i)
                body[i] = filler[i % sizeof(filler)];
            copy_bytes(body + offset, markers[kind].data, markers[kind].bytes);
            const auto whole = application_message_body_shape({body, sizeof(body)});
            const auto cut = application_message_body_shape({body, offset + markers[kind].bytes - 1});
            every_offset = every_offset && whole.optional == marker_optional[kind] &&
                           whole.objects == (kind == 3 ? 1u : 0u) && !cut.optional && !cut.objects;
        }
    check(every_offset, "optional admission finds each key, escape and brace at every offset of a 16-byte step");
    measurement("MEASURE history_snapshot_additional_committed_bytes=", committed_bytes(owner) - before_committed);
    const auto reservation = memory_mark(base);
    application_history_decode_storage_release(ui);
    check(!owner.base && !committed_bytes(owner) && memory_released(reservation) &&
        arena_account(ArenaTag::storage).committed == account.committed &&
        arena_account(ArenaTag::storage).arenas == account.arenas,
        "history actual account bank release frees reservation and its storage account");
    application_history_decode_storage_release(ui);
}

void history(AccountUiRuntime& ui) noexcept {
    if (!fresh_bank(ui) || !reset_models(ui)) { check(false, "history integration initializes"); return; }
    g_app.message_pump.catchup_required = true;
    MessageHistoryCatchup catchup{}; MessageHistoryQuery query{};
    check(message_history_catchup_begin(&catchup, &g_app.message_pump, 7, 25) &&
        message_history_catchup_take_query(&catchup, &query), "history actual catchup awaits first response");
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = rich_page.bytes;
    MessageHistoryRestResult accepted{}; MessageHistoryDecodeScratch scratch{};
    const auto before = catchup; const auto pump = g_app.message_pump; const auto store = g_app.message_view.store;
    const auto* base = ui.history_decode_storage.base;
    {
        CommitFailure failure(ui.history_decode_storage);
        check(failure.ready(), "history actual commit failure mapping initializes");
        if (failure.ready()) check(!application_message_history_catchup_response(ui, catchup, g_app.message_pump,
                response, rich_page, 100, &accepted, &scratch) && same(catchup, before) && same(g_app.message_pump, pump) &&
            same(g_app.message_view.store, store) && !ui.user_store.count && !ui.guild_member_store.count &&
            !committed_bytes(ui.history_decode_storage) && vm(base, MEM_RESERVE),
            "history production catchup boundary rejects real allocator failure before decode or model mutation");
    }
    const bool integrated = application_message_history_catchup_response(ui, catchup, g_app.message_pump, response, rich_page,
        100, &accepted, &scratch) && accepted.accepted() && accepted.decode.page.count == 1 &&
        catchup.state == MessageHistoryCatchupState::complete && content(500, utf8_literal("rich")) &&
        scratch.messages[0].mention_users.count == 1 && scratch.messages[0].member_roles.count == 2 &&
        scratch.messages[0].reactions.count == 1 && scratch.messages[0].attachments.count == 1 &&
        scratch.messages[0].embeds.count == 1 && scratch.messages[0].embed_fields.count == 1 &&
        scratch.messages[0].stickers.count == 1 && scratch.messages[0].components.count == 1 &&
        ui.history_decode_storage.base == base && committed_pools(ui.history_decode_storage) == 9;
    check(integrated, "history actual catchup retries admission and preserves all decoded rich output at stable bank address");
    const auto* rich = message_rich_store_find(ui.message_rich_store, 500);
    memset(ui.event_payload_scratch, 0xa5, sizeof(ui.event_payload_scratch));
    check(rich && rich->attachment_count == 1 && rich->embed_count == 1 && rich->sticker_count == 1 &&
        rich->component_count == 1 && content(500, utf8_literal("rich")) &&
        message_rich_store_string(ui.message_rich_store, rich->attachments[0].url).bytes,
        "history rich and message stores retain owned fidelity after decode content is reused");
    // A success with no body remains a decode failure, without allocating scratch.
    check(fresh_bank(ui) && reset_models(ui), "history empty response fixture resets");
    g_app.message_pump.catchup_required = true; catchup = {};
    check(message_history_catchup_begin(&catchup, &g_app.message_pump, 7, 25) &&
        message_history_catchup_take_query(&catchup, &query), "history empty response awaits page");
    response.body_bytes = 0;
    check(application_message_history_catchup_response(ui, catchup, g_app.message_pump, response, {}, 100,
        &accepted, &scratch) && accepted.error == MessageHistoryRestError::decode &&
        accepted.decode.error == MessageHistoryDecodeError::invalid_input &&
        !committed_bytes(ui.history_decode_storage), "history absent success body preserves classification and zero commitment");
}

void forwarded_history(AccountUiRuntime& ui) noexcept {
    constexpr auto body = utf8_literal(R"([
      {"id":"600","channel_id":"7","author":{"id":"21","username":"sender"},"content":"outer","timestamp":"2024-08-30T14:00:00Z",
       "message_reference":{"type":1,"message_id":"90","channel_id":"9"},"attachments":[{"id":"60","filename":"outer.txt","size":10,"url":"https://cdn.discordapp.com/attachments/7/60/outer.txt"}],
       "message_snapshots":[{"message":{"content":"quoted <@11>","timestamp":"2024-08-29T14:00:00Z","type":0,"mentions":[{"id":"11","username":"quoted-self"}],"attachments":[{"id":"61","filename":"inner.txt","size":11,"url":"https://cdn.discordapp.com/attachments/9/61/inner.txt"}]}}]},
      {"id":"599","channel_id":"7","author":{"id":"21","username":"sender"},"content":"second","timestamp":"2024-08-30T13:00:00Z",
       "message_reference":{"type":1,"message_id":"89","channel_id":"9"},"message_snapshots":[{"message":{"content":"second quote","timestamp":"2024-08-29T13:00:00Z","type":0,"attachments":[{"id":"62","filename":"second.txt","size":12,"url":"https://cdn.discordapp.com/attachments/9/62/second.txt"}]}}]}
    ])");
    check(fresh_bank(ui) && reset_models(ui), "forwarded production history fixture initializes");
    MessageHistoryDecodeScratch scratch{};
    check(application_message_decode_scratch(ui, &scratch), "forwarded fixture admits only ordinary base first");
    MessageHistoryCatchup catchup{}; MessageHistoryQuery query{};
    g_app.message_pump.catchup_required = true;
    check(message_history_catchup_begin(&catchup, &g_app.message_pump, 7, 25) &&
        message_history_catchup_take_query(&catchup, &query), "forwarded actual catchup awaits page");
    const auto before = catchup; const auto pump = g_app.message_pump;
    const auto store = g_app.message_view.store; const auto old_scratch = scratch;
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = body.bytes;
    MessageHistoryRestResult accepted{};
    {
        CommitFailure failure(ui.history_decode_storage);
        check(failure.ready() && !application_message_history_catchup_response(ui, catchup, g_app.message_pump,
            response, body, 100, &accepted, &scratch) && same(catchup, before) && same(pump, g_app.message_pump) &&
            same(store, g_app.message_view.store) && same_scratch(old_scratch, scratch),
            "forwarded admission denial precedes HTTP tracker, users and resident timeline mutation");
    }
    const bool ok = application_message_history_catchup_response(ui, catchup, g_app.message_pump,
        response, body, 100, &accepted, &scratch) && accepted.accepted() && accepted.decode.page.count == 2;
    check(ok, "forwarded production catchup retries optional admission and decodes two immutable snapshots");
    if (!ok) return;
    check(scratch.messages[0].attachments.count == 1 && scratch.messages[0].snapshot.attachments.count == 1 &&
        scratch.messages[0].attachments.data != scratch.messages[0].snapshot.attachments.data &&
        scratch.messages[0].snapshot.attachments.data != scratch.messages[1].snapshot.attachments.data &&
        scratch.messages[0].snapshot.attachments[0].id == 61 && scratch.messages[1].snapshot.attachments[0].id == 62,
        "history outer and each snapshot publish disjoint independent descriptor slices");
    const auto* rich = message_rich_store_find(ui.message_rich_store, 600);
    const auto* child = message_rich_store_snapshot(ui.message_rich_store, 600);
    const auto found = message_store_find(g_app.message_view.store, 600);
    const auto* message = found.ok() ? message_store_resolve(g_app.message_view.store, found.handle) : nullptr;
    check(rich && child && child->forwarded_snapshot_child && rich->attachment_count == 1 &&
        child->attachment_count == 1 && child->attachments[0].id == 61 &&
        utf8_equal(message_rich_store_string(ui.message_rich_store, child->snapshot.content), utf8_literal("quoted <@11>")) &&
        message && !(message->presentation_flags & message_presentation_mentions_current_user) &&
        user_store_find(ui.user_store, 11),
        "forwarded production history owns child media/text and hydrates quoted names without notifying outer mentions");
    memset(ui.event_payload_scratch, 0xa5, sizeof(ui.event_payload_scratch));
    check(content(600, utf8_literal("outer")) && child &&
        utf8_equal(message_rich_store_string(ui.message_rich_store, child->snapshot.content), utf8_literal("quoted <@11>")),
        "forwarded retained snapshot survives shared decode text arena reuse");
}

// A page of 25 messages at Discord's limits, each replying to one like it, passes the 256 KiB reply, the shared
// 64K-entry index and the 128 KiB text arena. It loads in the storage's large index and text, which the drain
// decommits. The next ordinary page uses the shared index and text again.
void long_history(AccountUiRuntime& ui) noexcept {
    check(fresh_bank(ui) && reset_models(ui), "long history fixture initializes");
    // The shared fixture holds four messages. The long page needs stores for 25 messages and their text.
    struct LongModels {
        MessageRecord records[32]; u32 order[32], heights[32]; u64 fenwick[32];
        MessageRichRecord rich_records[64]; u16 rich_order[64];
        u8 text[1 << 20], rich_text[1 << 20];
    };
    auto* models = static_cast<LongModels*>(VirtualAlloc(nullptr, sizeof(LongModels), MEM_RESERVE | MEM_COMMIT,
                                                         PAGE_READWRITE));
    auto& view = g_app.message_view;
    check(models && message_store_initialize(&view.store, {models->records, 32}, {models->order, 32},
            {models->text, sizeof(models->text)}) &&
        ui_variable_list_initialize(&view.list, {models->heights, 32}, {models->fenwick, 32}, 0, 100) &&
        message_timeline_initialize(&view.timeline, &view.store, &view.list, 100, 100, true) &&
        message_rich_store_initialize(&ui.message_rich_store, {models->rich_records, 64}, {models->rich_order, 32},
            {models->rich_text, sizeof(models->rich_text)}) &&
        message_timeline_bind_rich_store(&view.timeline, &ui.message_rich_store),
        "long history stores hold a page");
    if (!models) return;
    auto* body = static_cast<char*>(
        VirtualAlloc(nullptr, kMessageHistoryMaximumBodyBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(body != nullptr, "long history page allocates");
    if (!body) { VirtualFree(models, 0, MEM_RELEASE); return; }
    LongMessageWriter w{body, 0, kMaximalMessage, 7};
    w.put("[");
    for (u32 i = 0; i < kMessageHistoryRequestLimit; ++i) {
        if (i) w.put(",");
        w.message(9000 - i, 8000 - i);
    }
    w.put("]");
    const Utf8View page{body, w.used};
    measurement("MEASURE history_long_page_bytes=", w.used);
    g_app.message_pump.catchup_required = true;
    MessageHistoryCatchup catchup{}; MessageHistoryQuery query{};
    check(message_history_catchup_begin(&catchup, &g_app.message_pump, 7, 25) &&
        message_history_catchup_take_query(&catchup, &query), "long history catchup awaits page");
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = w.used;
    MessageHistoryRestResult accepted{}; MessageHistoryDecodeScratch scratch{};
    auto& storage = ui.history_decode_storage;
    constexpr u32 index_pool = static_cast<u32>(HistoryDecodePool::structurals);
    constexpr u32 text_pool = static_cast<u32>(HistoryDecodePool::text);
    const u8* index = storage.base + history_decode_pool_offset(index_pool);
    const u8* text = storage.base + history_decode_pool_offset(text_pool);
    const bool loaded = application_message_history_catchup_response(ui, catchup, g_app.message_pump, response, page,
        100, &accepted, &scratch) && accepted.accepted() && accepted.decode.page.count == kMessageHistoryRequestLimit;
    check(w.used > kAccountHistoryResponseBytes && w.used <= kMessageHistoryMaximumBodyBytes && loaded,
        "a page of 25 maximal replies loads");
    check(scratch.messages[0].id == 9000 && scratch.messages[0].content.bytes == kMaximalMessage.content &&
        scratch.messages[kMessageHistoryRequestLimit - 1].id == 9000 - kMessageHistoryRequestLimit + 1 &&
        reinterpret_cast<const u8*>(scratch.page_structurals.data) == index &&
        reinterpret_cast<const u8*>(scratch.content.data) == text &&
        scratch.page_structurals.count >= w.used / 2 + 1 && scratch.content.count >= w.used,
        "the long page decodes in the large index and text");
    const auto* stored = message_store_find_record(view.store, 9000);
    check(view.store.count == kMessageHistoryRequestLimit && stored && message_rich_store_find(ui.message_rich_store, 9000),
        "the timeline holds all 25 long messages and their rich records");
    const usize large = usize{storage.committed[index_pool]} + storage.committed[text_pool];
    measurement("MEASURE history_long_page_large_committed_bytes=", large);
    const usize before = committed_bytes(storage);
    const i64 accounted = arena_account(ArenaTag::storage).committed;
    application_message_decode_release_large(ui);
    check(!storage.committed[index_pool] && !storage.committed[text_pool] && vm(index, MEM_RESERVE) &&
        vm(text, MEM_RESERVE) && committed_bytes(storage) == before - large &&
        arena_account(ArenaTag::storage).committed == accounted - static_cast<i64>(large),
        "the drain decommits the large index and text and their storage account");
    check(application_message_decode_scratch(ui, &scratch, rich_page) &&
        scratch.page_structurals.data == ui.message_history_page_structurals &&
        scratch.content.data == reinterpret_cast<char*>(ui.event_payload_scratch) &&
        !storage.committed[index_pool] && !storage.committed[text_pool],
        "the next ordinary page uses the shared index and text and commits no large pool");
    VirtualFree(body, 0, MEM_RELEASE);
    check(reset_models(ui), "long history returns to the shared fixture");
    VirtualFree(models, 0, MEM_RELEASE);
}

void send(AccountUiRuntime& ui) noexcept {
    if (!fresh_bank(ui) || !reset_models(ui)) { check(false, "send integration initializes"); return; }
    const u64 nonce = queue_send(ui); check(nonce != 0, "send actual controller queued and submitted");
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = send_body.bytes;
    const auto controller = ui.message_composer_controller; const auto store = g_app.message_view.store;
    const auto rejection = g_app.message_rejection; const auto rejection_channel = g_app.message_rejection_channel_id;
    const u32 refresh_before = refreshes;
    {
        CommitFailure failure(ui.history_decode_storage); check(failure.ready(), "send failure mapping initializes");
        if (failure.ready()) check(!accept_message_send_response(response, send_body) &&
            same(ui.message_composer_controller, controller) && same(g_app.message_view.store, store) &&
            same(g_app.message_rejection, rejection) && g_app.message_rejection_channel_id == rejection_channel &&
            content(nonce, utf8_literal("local")) && refreshes == refresh_before && !committed_bytes(ui.history_decode_storage) &&
            !slowmode_starts,
            "send actual response entrypoint rejects commit failure before HTTP tracker, decode, model and UI mutation");
    }
    const auto* base = ui.history_decode_storage.base;
    check(accept_message_send_response(response, send_body) && content(900, utf8_literal("server")) &&
        !message_store_find(g_app.message_view.store, nonce).ok() && !ui.message_composer_controller.request_count &&
        !ui.message_composer_controller.inflight_nonce && committed_pools(ui.history_decode_storage) == 9 &&
        slowmode_starts == 1 && slowmode_channel == 7,
        "send actual response retries and reconciles authoritative output on first bank commitment");
    const usize committed = committed_bytes(ui.history_decode_storage);
    const auto* detail = message_rich_store_find(ui.message_rich_store, 900);
    check(detail && detail->attachment_count == 1 && detail->attachments[0].size == 64,
        "send actual response retains unchanged attachment fidelity");
    check(queue_send(ui) != 0, "send second actual request submits");
    response.body_bytes = second_send_body.bytes;
    check(accept_message_send_response(response, second_send_body) && content(902, utf8_literal("second")) &&
        ui.history_decode_storage.base == base && committed_bytes(ui.history_decode_storage) == committed &&
        slowmode_starts == 2 && slowmode_channel == 7,
        "send subsequent actual response reuses committed bank without allocation");
    check(queue_send(ui) != 0, "send slowmode request submits");
    response = {}; response.status_code = 429; response.rate_limited = true;
    response.rejection = {20016, true, false};
    response.retry_at_ms = clock_monotonic_milliseconds() + 8000;
    MessageComposerSubmit again{};
    check(accept_message_send_response(response, {}) && cooldown_channel == 7 && cooldown_ms != 0 &&
        cooldown_ms <= 8000 && slowmode_starts == 2 &&
        message_composer_controller_prepare_submit(&ui.message_composer_controller, response.retry_at_ms + 1, &again)
                .error == MessageComposerControllerError::not_found,
        "send slowmode refusal (20016) fails the message without a retry and starts the server cooldown");
}

void send_lifecycle(AccountUiRuntime& ui) noexcept {
    if (!reset_models(ui)) { check(false, "send cooldown lifecycle initializes"); return; }
    const auto saved_scene = g_app.message_composer_scene;
    auto& composer = g_app.message_composer;
    auto& controller = ui.message_composer_controller;
    g_app.message_composer_scene = {};
    g_app.message_composer_scene.active = true;
    g_app.message_composer_scene.model = &composer;
    g_app.message_composer_scene.channel_allows_send = true;
    check(message_composer_insert_utf8(&composer, utf8_literal("local")) == MessageComposerResult::changed &&
        queue_message_send() && controller.request_count == 1 && !controller.inflight_nonce &&
        !composer.bytes && !slowmode_starts,
        "send local queue admission without a submitted request does not predict slowmode");
    u64 queued_nonce = 0;
    for (const auto& request : controller.requests)
        if (request.occupied) { queued_nonce = request.nonce; break; }
    check(queued_nonce && message_composer_insert_utf8(&composer, utf8_literal("next draft")) ==
            MessageComposerResult::changed &&
        message_composer_controller_submit_failed(&controller, queued_nonce, clock_monotonic_milliseconds()).ok() &&
        !slowmode_starts && utf8_equal(message_composer_text(composer), utf8_literal("next draft")),
        "send local admission failure leaves the next draft without a predicted cooldown");
    const u32 pumps = history_pumps;
    check(application_message_send_confirmed() && controller.request_count == 2 && history_pumps == pumps + 1,
        "send: a confirmed send goes to the history lane at once, not at the next account event");
    g_app.message_composer_scene = saved_scene;

    struct RejectionCase { u16 status; RestClientError error; u32 code; const char* label; };
    constexpr RejectionCase rejections[] = {
        {403, RestClientError::none, 0, "send terminal 403 does not start predicted slowmode"},
        {403, RestClientError::none, 200000, "send AutoMod rejection does not start predicted slowmode"},
        {200, RestClientError::receive, 0, "send failed transport with 2xx status does not start predicted slowmode"},
        {429, RestClientError::none, 0, "send server retry wait does not start predicted slowmode"},
    };
    constexpr u64 retry_base = 900'000'000'000ull;
    for (const auto& rejection : rejections) {
        if (!reset_models(ui)) { check(false, "send rejection cooldown fixture initializes"); return; }
        const u64 nonce = queue_send(ui);
        RestClientResponse response{};
        response.status_code = rejection.status; response.error = rejection.error;
        response.rejection = {rejection.code, rejection.code != 0, false};
        response.rate_limited = rejection.status == 429;
        response.retry_at_ms = response.rate_limited ? retry_base + 500 : 0;
        check(nonce && accept_message_send_response(response, {}) && !slowmode_starts, rejection.label);
        if (response.rate_limited) {
            MessageComposerSubmit submission{};
            check(message_composer_controller_prepare_submit(&controller, retry_base + 499, &submission).error ==
                    MessageComposerControllerError::not_found &&
                message_composer_controller_prepare_submit(&controller, retry_base + 500, &submission).ok() &&
                submission.nonce == nonce && !slowmode_starts,
                "send authoritative 429 still refuses 499 and admits 500 without a local prediction");
        }
    }
    const Utf8View invalid_bodies[] = {{}, utf8_literal("{")};
    for (const auto body : invalid_bodies) {
        if (!reset_models(ui)) { check(false, "send invalid body cooldown fixture initializes"); return; }
        const u64 nonce = queue_send(ui);
        RestClientResponse response{}; response.status_code = 200; response.body_bytes = body.bytes;
        check(nonce && accept_message_send_response(response, body) && slowmode_starts == 1 &&
            slowmode_channel == 7 && !controller.inflight_nonce && controller.request_count == 1 &&
            content(nonce, utf8_literal("local")),
            "send successful receipt starts slowmode even when its absent or malformed body cannot reconcile");
    }
    if (!reset_models(ui)) { check(false, "send offscreen cooldown fixture initializes"); return; }
    const u64 offscreen_nonce = queue_send(ui);
    check(message_composer_controller_select_channel(&controller, 9).ok(), "send cooldown navigation selects another composer");
    ui.active_channel_id = 9;
    RestClientResponse success{}; success.status_code = 200; success.body_bytes = send_body.bytes;
    check(offscreen_nonce && accept_message_send_response(success, send_body) && slowmode_starts == 1 &&
        slowmode_channel == 7 && composer.channel_id == 9 && !controller.request_count,
        "send offscreen success starts cooldown for the captured request channel, not the active composer");
    check(!accept_message_send_response(success, send_body) && slowmode_starts == 1 && slowmode_channel == 7,
        "send duplicate receipt without an inflight request cannot restart any cooldown");

    for (u32 drained = 0; drained < 2; ++drained) {
        if (!reset_models(ui)) { check(false, "send Gateway-first cooldown fixture initializes"); return; }
        const u64 nonce = queue_send(ui);
        check(nonce && message_composer_controller_observe_gateway(&controller, nonce, 7, 11, 900,
            clock_monotonic_milliseconds()).ok(),
            "send Gateway-first cooldown observes delivery before its response");
        if (drained) {
            bool changed = false;
            MessageSendCompletion completion{};
            const u64 deadline = message_composer_controller_next_wake_at(controller);
            check(deadline && message_composer_controller_tick(&controller, deadline, &changed) &&
                message_composer_controller_take_completion(&controller, &completion) && completion.gateway_observed &&
                !controller.request_count && controller.inflight_nonce == nonce &&
                message_composer_controller_select_channel(&controller, 9).ok(),
                "send Gateway-first completion drains its request while retaining the pending HTTP nonce");
            ui.active_channel_id = 9;
        }
        check(accept_message_send_response(success, send_body) && !controller.inflight_nonce &&
            slowmode_starts == (drained ? 0u : 1u) && slowmode_channel == (drained ? 0u : 7u),
            drained ? "send drained late success has no request channel and cannot cool down the current channel"
                    : "send matched Gateway-first success predicts slowmode even without another model change");
    }

    // The send log lines, as master wrote them for each completion: queue, answer and echo times are explicit.
    if (!reset_models(ui)) { check(false, "send log fixture initializes"); return; }
    const auto queue_at = [&](u64 now) noexcept {
        message_composer_insert_utf8(&g_app.message_composer, utf8_literal("local"));
        const auto queued = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, now);
        return queued.ok() && message_composer_controller_mark_submitted(&controller, queued.nonce).ok() ? queued.nonce : 0;
    };
    // The send lines a consume writes, one after another.
    const auto logs = [&](const char* expected) noexcept {
        g_log_capture.bytes = 0;
        if (!consume_message_send_completions()) return false;
        char lines[512]; u32 bytes = 0;
        for (u32 at = 0; at < g_log_capture.bytes;) {
            u32 end = at;
            while (end < g_log_capture.bytes && g_log_capture.text[end] != '\n') ++end;
            constexpr Utf8View send_line = utf8_literal("[message] message_send_");
            if (end - at >= send_line.bytes && bytes_equal(g_log_capture.text + at, send_line.data, send_line.bytes) &&
                bytes + end + 1 - at <= sizeof(lines)) {
                copy_bytes(lines + bytes, g_log_capture.text + at, end + 1 - at);
                bytes += end + 1 - at;
            }
            at = end + 1;
        }
        u32 length = 0;
        while (expected[length]) ++length;
        return bytes == length && bytes_equal(lines, expected, length);
    };
    u64 nonce = queue_at(1000);
    check(nonce && message_composer_controller_observe_http(&controller, 200, MessageSendHttpDisposition::success, 1010).ok() &&
        message_composer_controller_observe_gateway(&controller, nonce, 7, 11, 900, 1025).ok() &&
        logs("[message] message_send_api_elapsed_ms=10\n[message] message_send_gateway_elapsed_ms=25\n"),
        "send log gives the API and Gateway latency of an answered and echoed send");
    nonce = queue_at(2000);
    GatewayMessageEvent page{}; page.id = 901; page.channel_id = 7; page.author_id = 11; page.nonce = nonce;
    page.fields = gateway_message_field_id | gateway_message_field_channel_id | gateway_message_field_author_id |
        gateway_message_field_nonce;
    bool confirmed = false;
    check(nonce && message_composer_controller_observe_http(&controller, 200, MessageSendHttpDisposition::success, 2010).ok() &&
        message_composer_controller_observe_history(&controller, {&page, 1}, &confirmed) && confirmed &&
        logs("[message] message_send_api_elapsed_ms=10\n[message] message_send_history_confirmed\n"),
        "send log gives the API latency and the history confirmation");
    nonce = queue_at(3000);
    bool expired = false;
    check(nonce && message_composer_controller_tick(&controller, 3000 + kMessageSendTimeoutMs, &expired) && logs("") &&
        message_composer_controller_observe_http(&controller, 200, MessageSendHttpDisposition::success, 33005).ok() &&
        message_composer_controller_observe_gateway(&controller, nonce, 7, 11, 902, 33007).ok() &&
        logs("[message] message_send_api_elapsed_ms=30005\n[message] message_send_gateway_elapsed_ms=30007\n"),
        "send log gives nothing for an expiry before an answer and the full latency of the late delivery");
}

void edit(AccountUiRuntime& ui) noexcept {
    if (!fresh_bank(ui) || !reset_models(ui)) { check(false, "edit integration initializes"); return; }
    check(message_store_upsert(&g_app.message_view.store, {900, 7, 11, 1725012296789ull, 0,
        utf8_literal("old"), 0}).ok(), "edit authoritative record exists");
    auto& edit = g_app.message_edit;
    check(message_edit_runtime_initialize(&edit) && message_edit_runtime_reserve(&edit, 6, 0), "edit real request storage initializes");
    copy_bytes(edit.content, "edited", 6); edit.content_bytes = 6; edit.channel_id = 7;
    edit.message_id = 900; edit.phase = MessageEditRequestPhase::submitting;
    copy_bytes(ui.response_shape_scratch.response, edit_body.data, edit_body.bytes);
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = edit_body.bytes;
    const auto before = edit; const auto store = g_app.message_view.store; const u32 refresh_before = refreshes;
    {
        CommitFailure failure(ui.history_decode_storage); check(failure.ready(), "edit failure mapping initializes");
        if (failure.ready()) check(!accept_message_edit_response(response) && same(edit, before) &&
            same(g_app.message_view.store, store) && content(900, utf8_literal("old")) &&
            bytes_equal(edit.content, "edited", 6) && refreshes == refresh_before && !committed_bytes(ui.history_decode_storage),
            "edit actual response entrypoint rejects commit failure before decode, reconciliation or request reset");
    }
    const auto* base = ui.history_decode_storage.base;
    check(accept_message_edit_response(response) && content(900, utf8_literal("edited")) &&
        !edit.message_id && !edit.content_bytes && edit.phase == MessageEditRequestPhase::idle &&
        committed_pools(ui.history_decode_storage) == 9,
        "edit actual response retries with original request and applies full fidelity after admission");
    const usize committed = committed_bytes(ui.history_decode_storage);
    edit.message_id = 900; edit.channel_id = 7; edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(response) && ui.history_decode_storage.base == base &&
        committed_bytes(ui.history_decode_storage) == committed && content(900, utf8_literal("edited")),
        "edit repeated response uses stable committed scratch without allocating");
    constexpr auto named_body = utf8_literal(
        R"({"id":"900","channel_id":"7","author":{"id":"11","username":"self"},"content":"edited","timestamp":"2024-08-30T12:00:00Z","edited_timestamp":"2024-08-30T13:00:00Z","mentions":[{"id":"12","username":"Named in edit"}]})");
    copy_bytes(ui.response_shape_scratch.response, named_body.data, named_body.bytes);
    response.body_bytes = named_body.bytes;
    edit.message_id = 900; edit.channel_id = 7; edit.phase = MessageEditRequestPhase::submitting;
    const UserRecord* named = accept_message_edit_response(response) ? user_store_find(ui.user_store, 12) : nullptr;
    check(named && utf8_equal(user_store_name(ui.user_store, *named), utf8_literal("Named in edit")),
        "edit response: a user that the edited text names joins the user cache");
    message_edit_runtime_release(&edit);
}

void caption_edit(AccountUiRuntime& ui) noexcept {
    if (!fresh_bank(ui) || !reset_models(ui) || !message_edit_runtime_initialize(&g_app.message_edit)) {
        check(false, "caption edit fixture initializes"); return;
    }
    auto& edit = g_app.message_edit;
    auto& composer = g_app.message_composer;
    g_app.message_composer_scene.channel_allows_send = true;
    const auto inserted = message_store_upsert(&g_app.message_view.store, {900, 7, 11, 1725012296789ull, 0, {}, 0});
    const auto* record = inserted.ok() ? message_store_resolve(g_app.message_view.store, inserted.handle) : nullptr;
    GatewayMessageAttachment attachment{}; attachment.id = 901; attachment.filename = utf8_literal("image.png");
    attachment.url = utf8_literal("https://cdn.discordapp.com/attachments/7/901/image.png"); attachment.size = 64;
    GatewayMessageEvent rich{}; rich.id = 900; rich.fields = gateway_message_field_attachments;
    rich.attachments = {&attachment, 1};
    check(record && message_rich_store_apply(&ui.message_rich_store, 900, record->revision, rich).ok(),
        "caption edit starts with authoritative owned attachment");
    message_composer_restore(&composer, 7, utf8_literal("draft"), 2, 4);
    check(application_reply_draft_set(800, false), "caption fixture actual draft owner retains reply target and ping policy");
    const bool sendable = application_thread_actions_channel_sendable(7);
    const bool available = application_message_edit_available(900);
    const bool began = available && begin_message_edit(900);
    check(sendable, "caption fixture actual scoped actor and role-derived channel can send");
    check(available, "caption fixture actual authoritative rich source is editable");
    check(began, "caption fixture production begin_message_edit admits source and saved draft");
    check(available && began && edit.editor_active &&
        !composer.bytes && application_reply_draft().message_id == 800 &&
        !application_reply_draft().mention_reply_author &&
        application_message_edit_retains_content(),
        "caption editor admits attachment-only message while saving reply and draft");
    check(message_composer_insert_utf8(&composer, utf8_literal("caption")) == MessageComposerResult::changed &&
        queue_message_edit() && edit.phase == MessageEditRequestPhase::queued && edit.content_bytes == 7 &&
        bytes_equal(edit.content, "caption", 7), "caption editor queues added text");
    const u32 admitted_notices = notice_begins;
    RestClientResponse failure{}; failure.status_code = 403;
    edit.phase = MessageEditRequestPhase::submitting;
    const u32 failures_before = notice_failures;
    check(accept_message_edit_response(failure) && edit.editor_active && edit.phase == MessageEditRequestPhase::idle &&
        composer.bytes == 7 && notice_failures == failures_before + 1 && notice_channel == 7 && notice_message == 900 &&
        notice_failed_before_reset, "caption edit permission failure retains draft and reports scoped notice before reset");
    check(queue_message_edit() && notice_begins == admitted_notices + 1,
        "caption edit retry admits a new scoped mutation notice");
    failure.error = RestClientError::timeout; edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(failure) && edit.phase == MessageEditRequestPhase::idle && composer.bytes == 7 &&
        notice_failures == failures_before + 2, "caption edit transport failure retains editable draft and emits notice");
    check(queue_message_edit(), "caption edit retry after transport failure queues");
    failure = {}; failure.status_code = 429; failure.rate_limited = true; failure.retry_at_ms = 123456;
    edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(failure) && edit.phase == MessageEditRequestPhase::retry_wait &&
        edit.retry_at_ms == 123456 && notice_failures == failures_before + 2,
        "caption edit authoritative rate limit retains request without terminal failure notice");
    failure.rejection.captcha = true;
    edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(failure) && edit.editor_active && edit.phase == MessageEditRequestPhase::idle &&
        notice_failures == failures_before + 3,
        "caption edit required-action rate limit terminates retry and preserves draft");
    check(queue_message_edit(), "caption fixture queues after required-action response");
    failure.rejection = {20022, true, false};
    edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(failure) && edit.editor_active && edit.phase == MessageEditRequestPhase::idle &&
        notice_failures == failures_before + 4,
        "caption edit crosspost limit (20022) fails the edit without a retry, as the desktop client does");
    check(queue_message_edit(), "caption fixture queues after the crosspost limit");
    constexpr auto caption_response = utf8_literal(
        R"({"id":"900","channel_id":"7","author":{"id":"11","username":"self"},"content":"caption","timestamp":"2024-08-30T12:00:00Z","edited_timestamp":"2024-08-30T13:00:00Z","attachments":[{"id":"901","filename":"image.png","size":64,"url":"https://cdn.discordapp.com/attachments/7/901/image.png"}]})");
    copy_bytes(ui.response_shape_scratch.response, caption_response.data, caption_response.bytes);
    RestClientResponse response{}; response.status_code = 200; response.body_bytes = caption_response.bytes;
    edit.phase = MessageEditRequestPhase::submitting;
    const u32 successes_before = notice_successes;
    check(accept_message_edit_response(response) && content(900, utf8_literal("caption")) && !edit.message_id &&
        composer.bytes == 5 && composer.anchor == 2 && composer.caret == 4 &&
        application_reply_draft().message_id == 800 && !application_reply_draft().mention_reply_author &&
        notice_successes == successes_before + 1 && notice_channel == 7 && notice_message == 900,
        "caption success restores saved draft selection and reply mention policy");
    record = message_store_resolve(g_app.message_view.store, message_store_find(g_app.message_view.store, 900).handle);
    const auto* owned = message_rich_store_find(ui.message_rich_store, 900);
    check(record && owned && owned->message_revision == record->revision && owned->attachment_count == 1 &&
        owned->attachments[0].id == 901, "caption PATCH response retains attachment at exact content revision");
    check(begin_message_edit(900) && message_composer_restore(&composer, 7, {}, 0, 0) && queue_message_edit() &&
        edit.phase == MessageEditRequestPhase::queued && !edit.content_bytes,
        "caption editor can clear text while retaining authoritative attachment");
    constexpr auto cleared_response = utf8_literal(
        R"({"id":"900","channel_id":"7","author":{"id":"11","username":"self"},"content":"","timestamp":"2024-08-30T12:00:00Z","edited_timestamp":"2024-08-30T14:00:00Z"})");
    copy_bytes(ui.response_shape_scratch.response, cleared_response.data, cleared_response.bytes);
    response.body_bytes = cleared_response.bytes; edit.phase = MessageEditRequestPhase::submitting;
    check(accept_message_edit_response(response) && content(900, {}) && application_message_edit_available(900),
        "caption-only clear preserves omitted attachment metadata through shared rich merge");
    ui.active_channel_id = 8;
    check(!application_message_edit_available(900) && !begin_message_edit(900),
        "caption edit cannot target a channel other than the active view");
    ui.active_channel_id = 7;
    check(begin_message_edit(900), "caption editor opens before attachment removal race");
    record = message_store_resolve(g_app.message_view.store, message_store_find(g_app.message_view.store, 900).handle);
    GatewayMessageEvent removed{}; removed.id = 900; removed.fields = gateway_message_field_attachments;
    check(record && message_rich_store_apply(&ui.message_rich_store, 900, record->revision, removed).ok() &&
        queue_message_edit() && edit.phase == MessageEditRequestPhase::idle &&
        !application_message_edit_retains_content(), "authoritative attachment removal blocks empty caption submission");
    check(cancel_message_edit_editor(), "removed attachment editor cancellation restores draft");
    record = message_store_resolve(g_app.message_view.store, message_store_find(g_app.message_view.store, 900).handle);
    check(record && message_rich_store_apply(&ui.message_rich_store, 900, record->revision, rich).ok(),
        "caption fixture restores authoritative attachment");

    check(message_store_upsert(&g_app.message_view.store, {902, 7, 11, 1725012296789ull, 0, utf8_literal("plain"), 0}).ok() &&
        begin_message_edit(902) && message_composer_restore(&composer, 7, {}, 0, 0) && queue_message_edit() &&
        edit.phase == MessageEditRequestPhase::idle && content(902, utf8_literal("plain")),
        "empty plain edit remains unsent and does not implicitly delete the message");
    check(cancel_message_edit_editor(), "plain empty editor cancellation restores draft");
    const u32 pumps = history_pumps;
    check(queue_message_edit_content(902, utf8_literal("from a plugin")) &&
        edit.phase == MessageEditRequestPhase::queued && history_pumps == pumps + 1,
        "edit: a queued content edit (plugin, s///) goes to the history lane at once, not at the next account event");
    reset_message_edit();
    check(begin_message_edit(900), "attachment editor reopens for admission race guards");
    // Change the resident revision without replacing its rich entry. The old
    // attachment cannot authorize an empty edit of this newer message.
    check(message_store_upsert(&g_app.message_view.store, {900, 7, 11, 1725012296789ull, 0, {}, 4}).ok() &&
        queue_message_edit() && edit.phase == MessageEditRequestPhase::idle &&
        !application_message_edit_available(900) && !application_message_edit_retains_content(),
        "stale rich revision cannot authorize empty caption submission");
    check(cancel_message_edit_editor(), "stale caption editor cancellation succeeds");
    const auto current = message_store_find(g_app.message_view.store, 900);
    record = current.ok() ? message_store_resolve(g_app.message_view.store, current.handle) : nullptr;
    check(record && message_rich_store_apply(&ui.message_rich_store, 900, record->revision, rich).ok() &&
        begin_message_edit(900), "caption fixture refreshes authoritative rich revision");
    g_app.message_composer_scene.channel_allows_send = false;
    check(queue_message_edit() && edit.phase == MessageEditRequestPhase::idle,
        "retained attachment cannot bypass channel send permission");
    g_app.message_composer_scene.channel_allows_send = true;
    composer.text[0] = static_cast<char>(0xc0); composer.bytes = 1;
    check(queue_message_edit() && edit.phase == MessageEditRequestPhase::idle,
        "retained attachment cannot bypass UTF-8 content validation");
    message_composer_restore(&composer, 7, {}, 0, 0);
    check(message_store_upsert(&g_app.message_view.store, {900, 7, 12, 1725012296789ull, 0, {}, 0}).ok() &&
        queue_message_edit() && edit.phase == MessageEditRequestPhase::idle,
        "caption submit rechecks author ownership after editor opens");
    check(cancel_message_edit_editor(), "foreign-author edit cancellation restores draft");
    check(message_store_upsert(&g_app.message_view.store, {903, 7, 11, 1725012296789ull, 0, utf8_literal("voice"), 1u << 13}).ok() &&
        !application_message_edit_available(903) && !begin_message_edit(903), "voice messages cannot enter caption editor");
    check(message_store_upsert(&g_app.message_view.store, {903, 7, 11, 1725012296789ull, 0, utf8_literal("component"), 1u << 15}).ok() &&
        !application_message_edit_available(903), "Components V2 cannot enter text caption editor");
    check(message_store_upsert(&g_app.message_view.store, {903, 7, 11, 1725012296789ull, 0, utf8_literal("restricted"), 0,
        MessageContentAvailability::restricted}).ok() && !application_message_edit_available(903),
        "unavailable message content cannot be replaced by caption editor");
    check(message_store_upsert(&g_app.message_view.store, {903, 7, 11, 1725012296789ull, 0, utf8_literal("pending"), 0,
        MessageContentAvailability::available, MessageDeliveryState::pending}).ok() && !application_message_edit_available(903),
        "pending local message cannot enter authoritative caption editor");
    message_edit_runtime_release(&edit);
    check(application_reply_draft_cancel(), "caption fixture clears retained reply through its real owner");
}

void run() noexcept {
    Win32SystemInfo system{}; GetSystemInfo(system.native()); const usize page = system.dwPageSize;
    auto* owner = static_cast<AccountUiRuntime*>(VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(owner != nullptr, "history actual production owner allocates"); if (!owner) return;
    g_app.account_ui = owner;
    measurement("MEASURE account_ui_owner_bytes=", sizeof(AccountUiRuntime));
    measurement("MEASURE history_decode_reserved_bytes=", kHistoryDecodeReservedBytes);
    measurement("MEASURE history_storage_owner_bytes=", sizeof(HistoryDecodeStorage));
    storage(*owner, page); history(*owner); forwarded_history(*owner); long_history(*owner);
    send(*owner); send_lifecycle(*owner); edit(*owner); caption_edit(*owner);
    const auto base = memory_mark(owner->history_decode_storage.base);
    application_history_decode_storage_release(*owner);
    check(!owner->history_decode_storage.base && memory_released(base), "history final production owner releases active reservation");
    g_app.account_ui = nullptr; g_app.account.instance = nullptr;
    g_app.account.status = {}; g_app.plugin_account_scope_serial = 0;
    VirtualFree(owner, 0, MEM_RELEASE);
}
}

// Presentation and attachment effects are unrelated to decode admission. The
// actual response implementations are linked unchanged into this fixture.
namespace maicord::app_detail {
ApplicationEmojiUse application_emoji_preferences_scan(Utf8View) noexcept {
    return {};
}
void application_emoji_preferences_track_message(const ApplicationEmojiUse&) noexcept {
}
UiSearchScene* application_search_scene() noexcept { return nullptr; }
bool application_search_source_ticket(u32, ApplicationSearchSourceTicket*) noexcept { return false; }
bool application_search_source_resolve(const ApplicationSearchSourceTicket&, bool,
                                     ApplicationSearchSourceView*) noexcept { return false; }
void application_message_mutation_notice_begin(ApplicationMessageMutationKind, u64 channel, u64 message) noexcept {
    ++history_decode_storage_test::notice_begins;
    history_decode_storage_test::notice_channel = channel; history_decode_storage_test::notice_message = message;
}
void application_message_mutation_notice_failed(ApplicationMessageMutationKind, u64 channel, u64 message,
                                               const RestClientResponse&) noexcept {
    ++history_decode_storage_test::notice_failures;
    history_decode_storage_test::notice_channel = channel; history_decode_storage_test::notice_message = message;
    history_decode_storage_test::notice_failed_before_reset = g_app.message_edit.message_id == message &&
        g_app.message_edit.channel_id == channel && g_app.message_edit.phase == MessageEditRequestPhase::submitting;
}
void application_message_mutation_notice_succeeded(ApplicationMessageMutationKind, u64 channel, u64 message) noexcept {
    ++history_decode_storage_test::notice_successes;
    history_decode_storage_test::notice_channel = channel; history_decode_storage_test::notice_message = message;
}
bool refresh_account_text(bool) noexcept { ++history_decode_storage_test::refreshes; return true; }
bool refresh_account_frame() noexcept { ++history_decode_storage_test::refreshes; return true; }
bool refresh_message_composer_ui() noexcept { ++history_decode_storage_test::refreshes; return true; }
bool pump_message_history() noexcept { ++history_decode_storage_test::history_pumps; return true; }
void reset_message_composer_caret_timing(bool) noexcept {}
void application_composer_text_input_suspend() noexcept {}
bool application_composer_text_input_composing() noexcept { return false; }
bool stop_local_typing(u64) noexcept { return true; }
bool application_composer_prepare_send(bool* handled) noexcept { *handled = false; return true; }
void application_composer_note_sent(u64 channel) noexcept {
    ++history_decode_storage_test::slowmode_starts;
    history_decode_storage_test::slowmode_channel = channel;
}
void application_composer_slowmode_cooldown(u64 channel, u64 send_ms, u64) noexcept {
    history_decode_storage_test::cooldown_channel = channel;
    history_decode_storage_test::cooldown_ms = send_ms;
}
bool application_mention_confirmation_request(bool* opened) noexcept {
    *opened = false;
    return true;
}
bool application_commands_send(bool* handled) noexcept { *handled = false; return true; }
bool application_plugins_compose(bool* handled) noexcept { *handled = false; return true; }
bool application_attachment_prepare_send(u64, Slice<UploadedAttachment>, Slice<u64>, u32* count, Slice<u64>) noexcept { *count = 0; return true; }
void application_attachment_did_queue(ConstSlice<u64>, u64) noexcept {}
bool application_attachment_send_refused(u64) noexcept { return true; }
void application_attachment_complete(u64) noexcept {}
void application_message_forward_completion(const MessageSendCompletion&) noexcept {}
}

extern "C" __declspec(noreturn) void WINAPI maicord_history_decode_storage_entry() noexcept {
    maicord::history_decode_storage_test::run();
    maicord::test_process_exit(maicord::history_decode_storage_test::failures ? 1 : 0);
}
