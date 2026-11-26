// Shipping broker with synthetic account REST receipts only. No account,
// credentials, network worker, catalog fetch, or cloud mutation is used.
#include "../../../src/app/media/gif_favorites.cpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "../../support/test_output.hpp"
#include "../../support/account_module_fake.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/released_memory.hpp"

namespace maicord::gif_favorites_runtime_test {
using namespace app_detail;
u32 failures, submits, callbacks;
AccountGifFavoritesOperation submitted_operation;
RestClientSubmitError admission;
u8 captured_patch[1024 * 1024];
u32 captured_bytes;
FavoriteBank* watch_bank;
bool callback_before_free;
MemoryMark transient; // The conditional write's transient storage, marked during admission.
usize transient_bytes;
constexpr auto saved = utf8_literal("https://example.test/saved.gif");
constexpr auto another = utf8_literal("https://example.test/new.gif");
constexpr auto third = utf8_literal("https://example.test/third.gif");
constexpr auto source = utf8_literal("https://example.test/preview.gif");
void check(bool pass, const char* message) noexcept {
    test_check(&failures, pass, message);
}
struct Binary {
    u8 bytes[8192];
    u32 used;
    void number(u64 value) noexcept {
        do {
            u8 part = static_cast<u8>(value & 127);
            value >>= 7;
            bytes[used++] = part | (value ? 128 : 0);
        } while (value);
    }
    void scalar(u32 field, u64 value) noexcept {
        number(field * 8);
        number(value);
    }
    void raw(ConstSlice<u8> value) noexcept {
        copy_bytes(bytes + used, value.data, value.count);
        used += value.count;
    }
    void message(u32 field, ConstSlice<u8> value) noexcept {
        number(field * 8 + 2);
        number(value.count);
        raw(value);
    }
    void text(u32 field, Utf8View value) noexcept {
        message(field, {reinterpret_cast<const u8*>(value.data), value.bytes});
    }
    ConstSlice<u8> view() const noexcept {
        return {bytes, used};
    }
};
void add(Binary& group, Utf8View key, u32 order, bool unknown = false) noexcept {
    Binary value{}, entry{};
    value.scalar(1, 1);
    value.text(2, source);
    value.scalar(3, 160);
    value.scalar(4, 90);
    value.scalar(5, order);
    if (unknown)
        value.scalar(88, 11);
    entry.text(1, key);
    entry.message(2, value.view());
    if (unknown)
        entry.scalar(77, 9);
    group.message(1, entry.view());
}
Binary proto(u32 version, bool first = true, bool second = false) noexcept {
    Binary versions{}, group{}, root{};
    versions.scalar(1, 1);
    versions.scalar(2, 1);
    versions.scalar(3, version);
    root.message(1, versions.view());
    if (first)
        add(group, saved, 1, true);
    if (second)
        add(group, another, 2);
    group.scalar(99, 7);
    root.message(2, group.view());
    return root;
}
u8 body_storage[32768];
Utf8View envelope(ConstSlice<u8> input, bool conflict = false) noexcept {
    char encoded[12000]{};
    const auto b64 = base64_encode(input, {encoded, sizeof(encoded)});
    check(b64.ok(), "fixture base64 encoding succeeds");
    ProtocolWriter writer{{body_storage, sizeof(body_storage)}, 0};
    protocol_writer_append_literal(&writer, "{\"settings\":\"");
    protocol_writer_append_bytes(&writer, {reinterpret_cast<const u8*>(encoded), b64.bytes});
    if (conflict)
        protocol_writer_append_literal(&writer, "\",\"out_of_date\":true}");
    else
        protocol_writer_append_literal(&writer, "\",\"out_of_date\":false}");
    return {reinterpret_cast<const char*>(body_storage), writer.used};
}
RestClientResponse response(u64 id, u16 code = 200) noexcept {
    RestClientResponse result{};
    result.request_id = id;
    result.status_code = code;
    return result;
}
bool complete(const RestClientResponse& result, Utf8View body) noexcept {
    const bool accepted = application_frecency_settings_response(result, body);
    application_gif_favorites_synchronize();
    return accepted;
}
// The request lane's turn, as the pump takes it after the favorites synchronized.
bool pending(u64 now) noexcept {
    application_gif_favorites_synchronize();
    return application_frecency_settings_pending(now);
}
bool send(u64 id, u64 now) noexcept {
    application_gif_favorites_synchronize();
    return application_frecency_settings_submit(id, now);
}
RestClientSubmitResult WINAPI submit(void*, AccountGifFavoritesOperation operation, ConstSlice<u8> patch,
                                     u64) noexcept {
    if (admission != RestClientSubmitError::none)
        return {admission};
    ++submits;
    submitted_operation = operation;
    captured_bytes = patch.count;
    check(patch.count <= sizeof(captured_patch),
          "submitted conditional envelope fits complete bounded capture");
    if (patch.count <= sizeof(captured_patch))
        copy_bytes(captured_patch, patch.data, patch.count);
    if (operation == AccountGifFavoritesOperation::update) {
        Win32MemoryInformation allocation{};
        check(VirtualQuery(patch.data, allocation.native(), sizeof(allocation)) && allocation.State == MEM_COMMIT,
              "conditional write holds owned transient storage during synchronous admission");
        transient = memory_mark(allocation.AllocationBase);
        transient_bytes = allocation.RegionSize;
    }
    check((operation == AccountGifFavoritesOperation::fetch && !patch.count) ||
              (operation == AccountGifFavoritesOperation::update && patch.count),
          "account helper receives only a fetch or a favorite group conditional patch");
    return {};
}
struct PatchEnvelope {
    JsonString settings;
    u64 version;
    bool found;
};
bool patch_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& e = *static_cast<PatchEnvelope*>(opaque);
    if (json_string_equals_ascii(name, utf8_literal("settings"))) {
        e.found = json_value_as_string(value, &e.settings);
        return e.found;
    }
    if (json_string_equals_ascii(name, utf8_literal("required_data_version")))
        return json_value_to_u64(value, &e.version);
    return false;
}
Binary patch_proto(u32* required) noexcept {
    u32 indexes[64]{};
    const Utf8View text{reinterpret_cast<const char*>(captured_patch), captured_bytes};
    const auto scanned = json_scan_structurals_avx1(text, {indexes, 64});
    PatchEnvelope e{};
    check(scanned.ok() &&
              json_visit_root_object(text, {indexes, scanned.count}, 8, patch_member, &e).ok() && e.found,
          "captured update has complete settings plus required version envelope");
    Binary result{};
    const auto decoded = base64_decode(e.settings.encoded, {result.bytes, sizeof(result.bytes)});
    check(decoded.ok(), "captured settings decode completely");
    result.used = decoded.bytes;
    *required = static_cast<u32>(e.version);
    return result;
}
Utf8View reply_patch(u32 version, bool conflict = false) noexcept {
    u32 required{};
    const auto patch = patch_proto(&required);
    Binary root{}, versions{};
    versions.scalar(1, 1);
    versions.scalar(2, 1);
    versions.scalar(3, version);
    root.message(1, versions.view());
    root.raw(patch.view());
    return envelope(root.view(), conflict);
}
bool contains(ConstSlice<u8> bytes, ConstSlice<u8> pattern) noexcept {
    for (u32 i = 0; i + pattern.count <= bytes.count; ++i)
        if (bytes_equal(bytes.data + i, pattern.data, pattern.count))
            return true;
    return false;
}
void configure() noexcept {
    g_app.account.instance = reinterpret_cast<void*>(1);
    g_account_fake.frecency_settings = submit;
    g_app.account.status.profile_id = 4;
    g_app.account.status.running = true;
    g_app.account_ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(g_app.account_ui != nullptr, "synthetic account identity allocation succeeds");
    if (g_app.account_ui)
        g_app.account_ui->chat_state.self_user_id = 7;
}
// A READY: a new session, whose missed updates never arrive.
void new_session() noexcept {
    GatewayClientEvent ready{};
    ready.kind = GatewayClientEventKind::ready;
    application_frecency_settings_gateway(ready, {});
    application_gif_favorites_synchronize();
}
// The shown favorites, from a GET of a new session.
void load(u64 id, u32 version, bool first = true, bool second = false) noexcept {
    if (g_app.gif_favorites && g_app.gif_favorites->failed && g_app.gif_favorites->visible)
        application_gif_favorites_set_visible(false); // explicit close/reopen retry
    new_session();
    const bool opened = application_gif_favorites_open();
    check(opened && pending(1) && send(id, 1),
          "lazy visible Favorites submits only through existing account primary API");
    const auto fixture = proto(version, first, second);
    check(complete(response(id), envelope(fixture.view())) &&
              application_gif_favorites_view().authoritative,
          "complete bounded snapshot publishes authoritative saved data");
}
// The account goes away: the favorites and the shared settings-proto/2 copy with them.
void release() noexcept {
    application_gif_favorites_release();
    application_frecency_settings_release();
}
// A partial USER_SETTINGS_PROTO_UPDATE of type 2 as the Gateway hands it over: the base64 text and the flag.
void remote_update(const Binary& groups) noexcept {
    static char payload[12000];
    const auto encoded = base64_encode(groups.view(), {payload, sizeof(payload) - 1});
    payload[encoded.bytes] = 1;
    GatewayClientEvent event{};
    event.kind = GatewayClientEventKind::dispatch;
    event.dispatch_kind = GatewayClientDispatchKind::frecency_settings;
    application_frecency_settings_gateway(event, {reinterpret_cast<const u8*>(payload), encoded.bytes + 1});
    application_gif_favorites_synchronize();
}
void hover_interest() noexcept {
    auto& ui = *g_app.account_ui;
    const u64 self = ui.chat_state.self_user_id;
    const bool channels = chat_state_store_initialize(&ui.chat_state, {ui.guild_record_storage, 2},
        {ui.guild_order_storage, 2}, {ui.channel_record_storage, 4}, {ui.channel_order_storage, 4},
        {ui.chat_state_name_storage, 4096}) &&
        chat_state_store_upsert_channel(&ui.chat_state, {70, 0, 0, utf8_literal("hover-dm"), 0, 0, 1}).ok() &&
        chat_state_store_upsert_channel(&ui.chat_state, {80, 0, 0, utf8_literal("other-dm"), 0, 0, 1}).ok();
    check(channels, "hover interest: real channel authority initializes in existing account storage");
    if (!channels) return;
    ui.chat_state.self_user_id = self;
    ui.channel_record_storage[0].actions = ui.channel_record_storage[1].actions =
        channel_action_view | channel_action_read_history;
    ui.active_channel_id = ui.chat_state.selected_channel_id = 70;
    ++g_app.plugin_account_scope_serial;

    application_gif_favorites_set_hovered(true);
    check(g_app.gif_favorites && g_app.gif_favorites->hovered && !g_app.gif_favorites->visible && send(300, 1),
          "hover interest: readable message hover owns a fetch without pretending the picker is visible");
    if (!g_app.gif_favorites) return;
    auto limited = response(300, 429);
    limited.rate_limited = true;
    limited.retry_at_ms = clock_monotonic_milliseconds() + 60'000;
    check(complete(limited, {}) && application_frecency_settings_next_wake() == limited.retry_at_ms,
          "hover interest: authoritative 429 delays hover fetch at the exact server floor");
    application_gif_favorites_set_hovered(false);
    const u32 left_submits = submits, left_callbacks = callbacks;
    const u64 left_revision = application_gif_favorites_view().revision;
    bool idle = true;
    for (u32 frame = 0; frame < 8; ++frame)
        idle = idle && !pending(limited.retry_at_ms) && !application_frecency_settings_next_wake();
    check(idle && !g_app.gif_favorites->hovered && !g_app.gif_favorites->visible &&
              !g_app.gif_favorites->fetch_wanted && submits == left_submits && callbacks == left_callbacks &&
              application_gif_favorites_view().revision == left_revision,
          "hover interest: leaving during delayed 429 retires all retry work and stays unchanged for 8 frames");

    application_gif_favorites_set_hovered(true);
    check(application_gif_favorites_open() && !pending(limited.retry_at_ms - 1) && send(301, limited.retry_at_ms),
          "hover interest: picker and message hover share one fetch, still after the server floor");
    limited.request_id = 301;
    limited.retry_at_ms += 1000;
    check(complete(limited, {}), "hover interest: shared fetch receives an authoritative retry deadline");
    application_gif_favorites_set_hovered(false);
    check(g_app.gif_favorites->visible && !g_app.gif_favorites->hovered &&
              application_frecency_settings_next_wake() == limited.retry_at_ms && !pending(limited.retry_at_ms - 1) &&
              send(302, limited.retry_at_ms),
          "hover interest: hover leave preserves the visible picker's interest and complete server floor");
    const auto authority = proto(80);
    check(complete(response(302), envelope(authority.view())) && application_gif_favorites_state(saved).confirmed,
          "hover interest: surviving picker fetch publishes one confirmed snapshot");
    release();

    check(application_gif_favorites_open(), "hover interest: picker opens a fresh broker");
    application_gif_favorites_set_hovered(true);
    check(send(303, 1), "hover interest: shared in-flight fetch starts");
    application_gif_favorites_set_visible(false);
    const u32 reused_callbacks = callbacks;
    const u64 reused_revision = application_gif_favorites_view().revision;
    for (u32 frame = 0; frame < 8; ++frame) application_gif_favorites_set_hovered(true);
    check(g_app.gif_favorites->hovered && !g_app.gif_favorites->visible && !pending(~u64{0}) &&
              callbacks == reused_callbacks && application_gif_favorites_view().revision == reused_revision,
          "hover interest: picker close preserves message hover and 8 repeated source refreshes reuse the exact fetch");
    // A pointer crossing GIFs leaves and re-enters hover many times while the load is in flight.
    const u32 crossing_submits = submits;
    bool quiet = true;
    for (u32 crossing = 0; crossing < 8; ++crossing) {
        application_gif_favorites_set_hovered(false);
        quiet = quiet && !pending(~u64{0});
        application_gif_favorites_set_hovered(true);
        quiet = quiet && !pending(~u64{0});
    }
    application_gif_favorites_set_hovered(false);
    check(quiet && submits == crossing_submits,
          "hover interest: leaving and re-entering hover keeps the one admitted GET without a resubmit");
    check(complete(response(303), envelope(authority.view())) && application_gif_favorites_view().authoritative &&
              application_gif_favorites_state(saved).confirmed && !application_frecency_settings_next_wake(),
          "hover interest: the GET completes after the hover left and publishes its snapshot");
    for (u32 crossing = 0; crossing < 8; ++crossing) {
        application_gif_favorites_set_hovered(true);
        application_gif_favorites_set_hovered(false);
    }
    application_gif_favorites_set_hovered(true);
    check(submits == crossing_submits && !pending(~u64{0}),
          "hover interest: later hovers reuse the snapshot without another request");
    // A failed load: a GIF hover asks again only after a hold, the picker at once.
    new_session();
    check(send(400, 1) && complete(response(400, 500), {}) && application_gif_favorites_view().failed,
          "hover interest: the hovered reload of a newer snapshot fails");
    const u32 failed_submits = submits;
    for (u32 crossing = 0; crossing < 8; ++crossing) {
        application_gif_favorites_set_hovered(false);
        application_gif_favorites_set_hovered(true);
    }
    const u64 now = clock_monotonic_milliseconds(), wake = application_frecency_settings_next_wake();
    check(submits == failed_submits && wake > now && !pending(wake - 1) && pending(wake),
          "hover interest: re-entering hover retries a failed load only after its hold");
    check(application_gif_favorites_open() && pending(now) && send(401, now) &&
              complete(response(401), envelope(authority.view())) && application_gif_favorites_view().authoritative,
          "hover interest: opening the picker retries the failed load at once");
    release();

    // A star on an animated WebP embed/attachment saves its proxy src as IMAGE (the
    // picker shows an <img>); only an MP4/WebM src is VIDEO.
    check(application_gif_favorites_format(utf8_literal(
              "https://images-ext-1.discordapp.net/external/sig/https/pbs.twimg.com/media/a.webp?format=webp")) ==
                  GifFavoriteFormat::image &&
              application_gif_favorites_format(utf8_literal(
                  "https://cdn.discordapp.com/attachments/1/2/cat.WEBP?ex=ff&is=1&hm=ab#x")) ==
                  GifFavoriteFormat::image &&
              application_gif_favorites_format(utf8_literal("https://media.discordapp.net/a/b/c.mp4?x=1")) ==
                  GifFavoriteFormat::video,
          "animated WebP favourites store IMAGE, MP4 stays VIDEO");
    application_gif_favorites_set_hovered(true);
    check(application_gif_favorites_toggle(another, source, 160, 90, GifFavoriteFormat::image) && send(305, 1),
          "hover interest: explicit queued mutation owns its prerequisite authority fetch");
    limited.request_id = 305;
    limited.retry_at_ms = clock_monotonic_milliseconds() + 60'000;
    check(complete(limited, {}), "hover interest: mutation authority fetch receives delayed 429");
    application_gif_favorites_set_hovered(false);
    check(!g_app.gif_favorites->visible && !g_app.gif_favorites->hovered && g_app.gif_favorites->queue_count == 1 &&
              application_frecency_settings_next_wake() == limited.retry_at_ms && !pending(limited.retry_at_ms - 1) &&
              send(306, limited.retry_at_ms),
          "hover interest: leaving preserves queued mutation authority and never shortens its delayed server floor");
    const auto empty = proto(81, false, false);
    check(complete(response(306), envelope(empty.view())) && send(307, 1) &&
              submitted_operation == AccountGifFavoritesOperation::update &&
              complete(response(307), reply_patch(82)) && application_gif_favorites_state(another).confirmed &&
              !application_frecency_settings_next_wake() && !pending(~u64{0}),
          "hover interest: queued choice confirms through one closed-UI mutation then returns to dormant scheduling");
    release();

    application_gif_favorites_set_hovered(true);
    check(send(308, 1), "hover interest: a hover fetch starts");
    auto* const reused_owner = g_app.gif_favorites;
    ++g_app.plugin_account_scope_serial;
    application_gif_favorites_synchronize();
    check(!reused_owner->hovered && !pending(~u64{0}),
          "hover interest: source scope replacement withdraws the stale hover");
    application_gif_favorites_set_hovered(true);
    check(g_app.gif_favorites == reused_owner && reused_owner->hovered &&
              reused_owner->hover_scope == g_app.plugin_account_scope_serial &&
              complete(response(308), envelope(authority.view())) &&
              application_gif_favorites_view().authoritative && !pending(~u64{0}),
          "hover interest: the account's fetch serves the rebound hover without a second request");
    new_session();
    check(send(310, 1), "hover interest: profile transition starts with an old-scope request");
    ++g_app.account.status.profile_id;
    ++ui.chat_state.self_user_id;
    application_gif_favorites_synchronize();
    check(!reused_owner->hovered && !application_gif_favorites_view().records.count,
          "hover interest: profile replacement clears old source interest and confirmed record borrows");
    application_gif_favorites_set_hovered(true);
    check(g_app.gif_favorites == reused_owner && complete(response(310), envelope(authority.view())) &&
              !application_gif_favorites_view().authoritative &&
              reused_owner->profile_id == g_app.account.status.profile_id && send(311, 1) &&
              complete(response(311), envelope(authority.view())),
          "hover interest: explicit new-profile hover reuses owner only after draining old receipt and fetching new authority");
    ui.active_channel_id = ui.chat_state.selected_channel_id = 80;
    application_gif_favorites_synchronize();
    check(!reused_owner->hovered, "hover interest: changing containing channel withdraws the old source");
    application_gif_favorites_set_hovered(true);
    check(reused_owner->hovered && reused_owner->hover_channel == 80 &&
              g_app.gif_favorites == reused_owner && !application_frecency_settings_next_wake(),
          "hover interest: same owner rebinds a fresh readable channel without refetching account-wide authority");
    ++g_app.load_trace.channel_epoch;
    application_gif_favorites_synchronize();
    check(!reused_owner->hovered && !application_frecency_settings_next_wake(),
          "hover interest: channel ABA retires an old source even when active and selected IDs match again");
    application_gif_favorites_set_hovered(true);
    check(g_app.gif_favorites == reused_owner && reused_owner->hovered &&
              reused_owner->hover_epoch == g_app.load_trace.channel_epoch && !application_frecency_settings_next_wake(),
          "hover interest: repeated setter admits a fresh channel epoch on the same retained owner");
    ui.chat_state.selected_channel_id = 70;
    application_gif_favorites_synchronize();
    application_gif_favorites_set_hovered(true);
    check(!reused_owner->hovered && !application_frecency_settings_next_wake(),
          "hover interest: stale selected-channel mismatch cannot retain or reestablish message interest");
    ui.chat_state.selected_channel_id = 80;
    application_gif_favorites_set_hovered(true);
    ui.channel_record_storage[1].actions = 0;
    application_gif_favorites_synchronize();
    application_gif_favorites_set_hovered(true);
    check(!reused_owner->hovered && !application_frecency_settings_next_wake(),
          "hover interest: unreadable containing channel cannot retain or reestablish message interest");
    release();
}
// A FavoriteGIF the official client saved (key without the attachment
// signature) reads as favourited from the signed URL a message carries, and a
// save from MaiCord writes the same normalised key and an animated src.
void discord_form() noexcept {
    const auto saved_key = utf8_literal("https://cdn.discordapp.com/attachments/1/2/cat.gif");
    const auto signed_url = utf8_literal("https://cdn.discordapp.com/attachments/1/2/cat.gif?ex=ff&is=1&hm=ab");
    Binary versions{}, group{}, root{};
    versions.scalar(1, 1);
    versions.scalar(2, 1);
    versions.scalar(3, 90);
    root.message(1, versions.view());
    add(group, saved_key, 1);
    root.message(2, group.view());
    check(application_gif_favorites_open() && pending(1) && send(400, 1) &&
              complete(response(400), envelope(root.view())) &&
              application_gif_favorites_state(signed_url).confirmed &&
              application_gif_favorites_state(saved_key).confirmed,
          "Discord form: a favourite saved without the attachment signature reads as favourited from the signed URL");
    const auto webp = utf8_literal("https://cdn.discordapp.com/attachments/1/3/dog.webp?ex=ff&is=1&hm=ab");
    const auto webp_src = utf8_literal("https://media.discordapp.net/attachments/1/3/dog.webp?ex=ff&is=1&hm=ab");
    check(application_gif_favorites_toggle(webp, webp_src, 320, 180, GifFavoriteFormat::video) &&
              application_gif_favorites_state(webp).pending && send(401, 1),
          "Discord form: saving an animated WebP attachment queues one update");
    u32 required{};
    const auto patch = patch_proto(&required);
    const auto bytes = [](Utf8View text) noexcept {
        return ConstSlice<u8>{reinterpret_cast<const u8*>(text.data), text.bytes};
    };
    const u8 video[]{0x08, 0x02};
    check(contains(patch.view(), bytes(utf8_literal("https://cdn.discordapp.com/attachments/1/3/dog.webp"))) &&
              !contains(patch.view(), bytes(utf8_literal("cdn.discordapp.com/attachments/1/3/dog.webp?"))) &&
              contains(patch.view(),
                       bytes(utf8_literal("https://media.discordapp.net/attachments/1/3/dog.webp?ex=ff&is=1&hm=ab&"
                                          "animated=true"))) &&
              !contains(patch.view(), {video, 2}),
          "Discord form: the key drops ex/is/hm, the src gains animated=true, and a WebP saves as IMAGE");
    check(complete(response(401), reply_patch(91)) &&
              application_gif_favorites_state(webp).confirmed,
          "Discord form: the saved WebP reads as favourited from its signed URL");
    release();
}
// A change on another device and the echo of this client's save arrive as USER_SETTINGS_PROTO_UPDATE, which carries
// the changed group: neither costs a GET. On master each one sent the next shown picker to GET settings-proto/2.
void remote_changes() noexcept {
    load(500, 80);
    const u32 before = submits;
    remote_update(proto(81, true, true));
    check(application_gif_favorites_state(another).confirmed && application_gif_favorites_view().authoritative &&
              !pending(~u64{0}) && submits == before,
          "a favorite saved on another device shows without a GET");
    Binary stickers{};
    stickers.message(3, {});
    const u64 revision = application_gif_favorites_view().revision;
    remote_update(stickers);
    check(application_gif_favorites_view().revision == revision && !pending(~u64{0}),
          "an update of a group no feature reads changes nothing");
    check(application_gif_favorites_toggle(third, source, 90, 90, GifFavoriteFormat::image) && send(501, 1),
          "a save starts");
    u32 required{};
    const auto sent = patch_proto(&required);
    Binary echo{}, versions{};
    versions.scalar(1, 1);
    versions.scalar(2, 1);
    versions.scalar(3, 82);
    echo.message(1, versions.view());
    echo.raw(sent.view());
    remote_update(echo);
    check(required == 81 && application_gif_favorites_state(third).confirmed && !pending(~u64{0}),
          "the echo of a save, ahead of its answer, shows the saved favorite");
    check(complete(response(501), reply_patch(82)) && !application_gif_favorites_state(third).pending &&
              !application_gif_favorites_view().failed && !pending(~u64{0}) && submits == before + 1,
          "the save's echo and answer cost no GET");
    release();
}
// Another feature on the settings lane: one group (application_command_frecency) it writes whole.
bool other_saved;
u32 other_write(Slice<u8> output) noexcept {
    constexpr u8 group[]{7 * 8 + 2, 2, 8, 1};
    if (output.count >= sizeof(group))
        copy_bytes(output.data, group, sizeof(group));
    return sizeof(group);
}
void other_answer(FrecencySaveOutcome outcome) noexcept {
    other_saved = outcome == FrecencySaveOutcome::saved;
}
constexpr FrecencyWriter kOther{other_write, other_answer};
// Saves by two features share one copy and one data version: a save by one leaves the other's copy current. On master
// each feature held its own copy and version, and a save by one sent the other to GET settings-proto/2 again.
void shared_lane() noexcept {
    load(600, 90);
    const u32 before = submits;
    check(application_gif_favorites_toggle(third, source, 90, 90, GifFavoriteFormat::image) && send(601, 1),
          "shared lane: a favorite save starts");
    application_frecency_settings_save(&kOther, 1);
    check(!pending(~u64{0}), "shared lane: the second feature's save waits for the first answer");
    u32 required{};
    const auto first = patch_proto(&required);
    check(required == 90 && user_settings_proto_group(first.view(), 2).count &&
              !user_settings_proto_group(first.view(), 7).count &&
              complete(response(601), reply_patch(91)) && application_gif_favorites_state(third).confirmed,
          "shared lane: the first save carries its group alone and its answer confirms it");
    check(send(602, 1) && submitted_operation == AccountGifFavoritesOperation::update,
          "shared lane: the second save goes next");
    const auto second = patch_proto(&required);
    check(required == 91 && user_settings_proto_group(second.view(), 7).count &&
              !user_settings_proto_group(second.view(), 2).count,
          "shared lane: the second save builds on the data version of the first answer");
    // The server answers with every group: the favorites of the first save and the second save's group.
    Binary stored{}, versions{};
    versions.scalar(1, 1);
    versions.scalar(2, 1);
    versions.scalar(3, 92);
    stored.message(1, versions.view());
    stored.raw(first.view());
    stored.raw(second.view());
    check(complete(response(602), envelope(stored.view())) && other_saved &&
              application_gif_favorites_state(third).confirmed && !pending(~u64{0}) && submits == before + 2,
          "shared lane: two saves by two features cost no GET");
    // Both features due at once: one PATCH carries both groups.
    other_saved = false;
    application_frecency_settings_save(&kOther, 1);
    check(application_gif_favorites_toggle(another, source, 90, 90, GifFavoriteFormat::image) && send(603, 1),
          "shared lane: two due saves start");
    const auto both = patch_proto(&required);
    check(required == 92 && user_settings_proto_group(both.view(), 2).count &&
              user_settings_proto_group(both.view(), 7).count && complete(response(603), reply_patch(93)) &&
              other_saved && !application_gif_favorites_state(another).pending && !pending(~u64{0}) &&
              submits == before + 3,
          "shared lane: due saves by two features go in one PATCH");
    application_frecency_settings_save(&kOther, 0);
    release();
}
void run() noexcept {
    configure();
    if (!g_app.account_ui)
        return;
    for (u32 i = 0; i < 8; ++i) {
        pending(1);
        application_gif_favorites_view();
        application_gif_favorites_state(saved);
    }
    check(!g_app.gif_favorites && !submits && !application_frecency_settings_next_wake(),
          "dormant broker commits zero owner banks and performs zero account work");
    load(101, 10);
    const auto original = application_gif_favorites_view();
    check(original.records.count == 1 && utf8_equal(original.records[0].url, saved) &&
              application_gif_favorites_state(saved).confirmed &&
              !application_gif_favorites_state(another).confirmed,
          "JSON settings decode owns exact sorted record URLs and membership accelerator");
    const u32 stable_callbacks = callbacks, stable_submits = submits;
    for (u32 i = 0; i < 8; ++i) {
        application_gif_favorites_open();
        application_gif_favorites_set_visible(true);
    }
    check(callbacks == stable_callbacks && submits == stable_submits &&
              application_gif_favorites_view().revision == original.revision &&
              !application_frecency_settings_next_wake(),
          "repeated visible open is idempotent with no revision invalidation frame callbacks or network "
          "wake");
    const auto identical_bank = g_app.gif_favorites->bank;
    new_session();
    const auto identical_snapshot = proto(10);
    check(send(1000, 1) &&
              complete(response(1000), envelope(identical_snapshot.view())) &&
              g_app.gif_favorites->bank == identical_bank &&
              application_gif_favorites_view().data_revision == original.data_revision,
          "identical refreshed group preserves immutable record borrows and preview data revision");
    check(application_gif_favorites_toggle(another, source, 160, 90, GifFavoriteFormat::image),
          "explicit favorite mutation is queued");
    const auto queued = application_gif_favorites_view();
    check(queued.data_revision == original.data_revision && queued.revision != original.revision &&
              !application_gif_favorites_state(another).confirmed &&
              application_gif_favorites_state(another).pending &&
              application_gif_favorites_state(saved).confirmed,
          "pending state changes keep confirmed bank and preview data revision immutable");
    check(!application_gif_favorites_toggle(another, source, 160, 90, GifFavoriteFormat::image),
          "same URL cannot enqueue conflicting actions while pending");
    check(send(102, 1) &&
              submitted_operation == AccountGifFavoritesOperation::update,
          "conditional favorite update serializes through primary API");
    check(
        transient_bytes < 16 * 1024 && memory_released(transient),
        "tiny mutation commits below 16 KiB transient scratch and JSON and releases both after admission");
    u32 required{};
    const auto patch = patch_proto(&required);
    constexpr u8 group_unknown[]{0x98, 0x06, 0x07}, entry_unknown[]{0xe8, 0x04, 0x09},
        value_unknown[]{0xc0, 0x05, 0x0b};
    check(
        required == 10 && contains(patch.view(), {group_unknown, sizeof(group_unknown)}) &&
            contains(patch.view(), {entry_unknown, sizeof(entry_unknown)}) &&
            contains(patch.view(), {value_unknown, sizeof(value_unknown)}),
        "write uses last authoritative dataVersion and preserves every opaque group entry and value field");
    check(!application_frecency_settings_response(response(999), {}) && !pending(~u64{0}),
          "an unrelated receipt leaves the exact request in flight");
    watch_bank = g_app.gif_favorites->bank;
    callback_before_free = false;
    const auto old_bank = memory_mark(watch_bank);
    check(complete(response(102), reply_patch(11)) && application_gif_favorites_state(another).confirmed &&
              !application_gif_favorites_state(another).pending &&
              application_gif_favorites_view().data_revision != original.data_revision &&
              callback_before_free && memory_released(old_bank) && !pending(1),
          "verified result swaps immutable bank with callback before borrowed old bank free");
    watch_bank = nullptr;
    const bool bank_owned = g_app.gif_favorites && g_app.gif_favorites->bank && g_app.gif_favorites->bank->bytes;
    check(application_gif_favorites_toggle(saved, source, 160, 90, GifFavoriteFormat::image) && send(103, 1),
          "confirmed removal is pending");
    application_gif_favorites_set_visible(false);
    check(application_gif_favorites_state(saved).confirmed && g_app.gif_favorites->queue_count == 1 &&
              !pending(~u64{0}),
          "closing gallery preserves account owned explicit mutation and confirmed star");
    auto failed = response(103);
    failed.error = RestClientError::timeout;
    check(complete(failed, {}) && application_gif_favorites_state(saved).confirmed &&
              application_gif_favorites_state(saved).failed &&
              !application_gif_favorites_state(saved).pending &&
              !pending(~u64{0}) && !application_frecency_settings_next_wake(),
          "ambiguous mutation failure preserves confirmed star and never blindly replays action");
    load(104, 11, true, true);
    check(application_gif_favorites_toggle(saved, source, 160, 90, GifFavoriteFormat::image) &&
              application_gif_favorites_toggle(third, source, 100, 100, GifFavoriteFormat::image) && send(105, 1),
          "distinct queued actions serialize");
    const auto conflict_snapshot = proto(20, true, true);
    check(complete(response(105), envelope(conflict_snapshot.view(), true)) &&
              application_gif_favorites_state(saved).pending && !application_gif_favorites_view().failed &&
              send(106, 1),
          "an out-of-date answer writes the change once more on the returned settings");
    patch_proto(&required);
    check(required == 20, "the second write uses the returned dataVersion");
    const auto second_conflict = proto(21, true, true);
    check(
        complete(response(106), envelope(second_conflict.view(), true)) &&
            application_gif_favorites_state(saved).confirmed &&
            application_gif_favorites_state(saved).failed &&
            !application_gif_favorites_state(saved).pending &&
            application_gif_favorites_state(third).pending && application_gif_favorites_view().failed &&
            application_gif_favorites_view().status.bytes,
        "a second out-of-date answer discards the conflicting action and requires explicit retry");
    check(send(107, 1), "other queued action rebases on returned authoritative conflict snapshot");
    patch_proto(&required);
    check(required == 21, "distinct queued update uses newly returned dataVersion");
    auto limited = response(107, 429);
    limited.rate_limited = true;
    limited.retry_at_ms = clock_monotonic_milliseconds() + 1000;
    check(complete(limited, {}) && application_frecency_settings_next_wake() == limited.retry_at_ms &&
              !pending(limited.retry_at_ms - 1) && send(1070, limited.retry_at_ms),
          "server rejected rate limit retry respects exact bounded deadline");
    check(complete(response(1070), reply_patch(22)) && application_gif_favorites_state(third).confirmed,
          "verified rebased queued action completes after bounded rate retry");
    // Gateway type2/READY/RESUMED revision invalidates admission without timers.
    application_gif_favorites_set_visible(false);
    new_session();
    check(!pending(~u64{0}) && !application_frecency_settings_next_wake(),
          "hidden Gateway settings update performs no idle network poll");
    check(application_gif_favorites_open() && send(108, 1), "visible invalidated cache lazily reloads");
    application_gif_favorites_set_visible(false);
    check(!pending(~u64{0}), "closing keeps the admitted fetch in flight instead of cancelling it");
    const auto closed_snapshot = proto(25);
    check(complete(response(108), envelope(closed_snapshot.view())) && application_gif_favorites_view().authoritative &&
              !pending(~u64{0}) && !application_frecency_settings_next_wake(),
          "the closed fetch publishes its snapshot and starts nothing more");
    load(109, 30, true, false);
    check(application_gif_favorites_toggle(another, source, 160, 90, GifFavoriteFormat::image) && send(110, 1),
          "source generation fixture submits mutation");
    new_session();
    check(complete(response(110), reply_patch(31)) && application_gif_favorites_state(another).confirmed &&
              !application_gif_favorites_state(another).pending && !application_gif_favorites_state(another).failed &&
              !pending(1),
          "a new session during a save keeps the save's answer, which confirms the action");
    new_session();
    check(send(111, 1), "a new session fetches the shown favorites again");
    ++g_app.account.status.profile_id;
    ++g_app.account_ui->chat_state.self_user_id;
    application_gif_favorites_synchronize();
    check(!application_gif_favorites_view().records.count && !application_gif_favorites_state(saved).confirmed,
          "account scope switch invalidates borrowed confirmed data");
    const auto foreign = proto(99, true, true);
    check(complete(response(111), envelope(foreign.view())) && !application_gif_favorites_view().records.count &&
              g_app.gif_favorites->profile_id == g_app.account.status.profile_id,
          "old profile self completion drains without publishing into new scope");
    release();
    // Queue allocation is lazy and bounded, and it copies caller strings.
    load(112, 40, false, false);
    const bool queue_lazy = !g_app.gif_favorites->queue;
    char urls[8][64]{};
    for (u32 i = 0; i < 8; ++i) {
        ProtocolWriter writer{{reinterpret_cast<u8*>(urls[i]), sizeof(urls[i])}, 0};
        protocol_writer_append_literal(&writer, "https://example.test/queued-");
        protocol_writer_append_u64(&writer, i);
        check(application_gif_favorites_toggle({urls[i], writer.used}, source, 90, 90,
                                               GifFavoriteFormat::image),
              "bounded queue admits each distinct explicit action");
        urls[i][0] = 'X';
    }
    check(g_app.gif_favorites->queue_count == 8 && g_app.gif_favorites->queue[0].url[0] == 'h' &&
              queue_lazy && g_app.gif_favorites->queue &&
              !application_gif_favorites_toggle(third, source, 90, 90, GifFavoriteFormat::image) &&
              g_app.gif_favorites->queue_count == 8,
          "queue copies exact action strings allocates only lazily and rejects ninth without truncation");
    admission = RestClientSubmitError::busy;
    check(!send(113, 1) && !application_frecency_settings_next_wake(),
          "busy primary admission cannot spin on zero deadline");
    admission = RestClientSubmitError::none;
    check(send(114, 1), "primary lane completion can retry busy admission normally");
    // Joined-account release may retire exact pending receipt directly.
    const MemoryMark teardown[]{memory_mark(application_frecency_settings_message().data),
                                memory_mark(g_app.gif_favorites->queue), memory_mark(g_app.gif_favorites->bank),
                                memory_mark(g_app.gif_favorites)};
    release();
    check(!g_app.gif_favorites && memory_released(teardown[0]) && memory_released(teardown[1]) &&
              memory_released(teardown[2]) && memory_released(teardown[3]),
          "joined teardown releases the settings copy, the owner, its queue and its confirmed bank");
    load(115, 50, true, false);
    check(application_gif_favorites_toggle(third, source, 90, 90, GifFavoriteFormat::image) && send(116, 1),
          "bounded rate retry fixture starts explicit action");
    for (u32 attempt = 0; attempt < 3; ++attempt) {
        auto rejected = response(116 + attempt, 429);
        rejected.rate_limited = true;
        rejected.retry_at_ms = clock_monotonic_milliseconds() + 1000;
        check(complete(rejected, {}), "bounded rate receipt drains exact rejected attempt");
        if (attempt < 2)
            check(send(117 + attempt, rejected.retry_at_ms),
                  "rejected rate retry is admitted only within three attempt bound");
    }
    check(!pending(~u64{0}) && !application_gif_favorites_state(third).pending &&
              application_gif_favorites_state(third).failed &&
              application_gif_favorites_state(saved).confirmed,
          "third rejected rate receipt stops retries preserving confirmed authority display");
    const auto failed_callbacks = callbacks;
    application_gif_favorites_open();
    application_gif_favorites_set_visible(true);
    check(callbacks == failed_callbacks && !pending(~u64{0}) && !application_frecency_settings_next_wake(),
          "repeated open after failure cannot restart an idle retry loop");
    for (u32 terminal = 0; terminal < 2; ++terminal) {
        load(1900 + terminal * 2, 55 + terminal, true, false);
        check(application_gif_favorites_toggle(third, source, 90, 90, GifFavoriteFormat::image) &&
                  send(1901 + terminal * 2, 1),
              "terminal rate fixture starts one explicit favorite action");
        auto rejected = response(1901 + terminal * 2, 429);
        rejected.rate_limited = terminal != 0;
        rejected.retry_at_ms = terminal ? 0 : clock_monotonic_milliseconds() + 5000;
        check(complete(rejected, {}) && !pending(~u64{0}) && !application_frecency_settings_next_wake() &&
                  application_gif_favorites_state(third).failed &&
                  !application_gif_favorites_state(third).pending,
              "terminal 429 or missing server deadline retires the action without automatic retry");
    }
    load(200, 60, false, false);
    static char boundary_urls[4][kMediaCatalogMaximumUrlBytes + 1];
    static char boundary_source[kMediaCatalogMaximumUrlBytes];
    memset(boundary_source, 's', sizeof(boundary_source));
    constexpr char source_prefix[] = "https://example.test/";
    copy_bytes(boundary_source, source_prefix, sizeof(source_prefix) - 1);
    constexpr u32 lengths[]{2048, 1024, 1025, 2049};
    for (u32 i = 0; i < 4; ++i) {
        memset(boundary_urls[i], 'a' + i, lengths[i]);
        constexpr char prefix[] = "https://example.test/";
        copy_bytes(boundary_urls[i], prefix, sizeof(prefix) - 1);
        const Utf8View action_source = i ? source : Utf8View{boundary_source, sizeof(boundary_source)};
        const bool accepted = application_gif_favorites_toggle(
            {boundary_urls[i], lengths[i]}, action_source, 90, 90, GifFavoriteFormat::image);
        check(accepted == (i < 3),
              "catalog URL bounds accept 1024 1025 2048 bytes and reject 2049 without truncation");
        if (i < 3) {
            check(g_app.gif_favorites->queue[i].url_bytes == lengths[i] &&
                      bytes_equal(g_app.gif_favorites->queue[i].url, boundary_urls[i], lengths[i]),
                  "catalog length boundary action owns every exact URL byte");
            boundary_urls[i][0] = 'X';
        }
    }
    check(g_app.gif_favorites->queue_count == 3 && g_app.gif_favorites->queue[0].url[0] == 'h' &&
              g_app.gif_favorites->queue[0].src_bytes == 2048 && send(201, 1),
          "full catalog 2048 byte key survives copied queue and bounded patch planning");
    const auto long_patch = patch_proto(&required);
    check(required == 60 && gif_favorites_measure(user_settings_proto_group(long_patch.view(), 2)).ok() &&
              memory_released(transient),
          "full catalog key emits complete valid protobuf and releases derived transient storage");
    release();
    // A fetch required by an explicit queued change is account-owned, even if
    // the gallery that originated the action closes before authority arrives.
    check(application_gif_favorites_open() &&
              application_gif_favorites_toggle(another, source, 160, 90, GifFavoriteFormat::image) && send(202, 1),
          "queued change fetch fixture begins before first authoritative snapshot");
    application_gif_favorites_set_visible(false);
    check(g_app.gif_favorites->queue_count == 1 && !pending(~u64{0}),
          "closing preserves exact authority fetch required by account owned queued action without refetch");
    const auto empty_authority = proto(70, false, false);
    check(complete(response(202), envelope(empty_authority.view())) && pending(1) && send(203, 1) &&
              submitted_operation == AccountGifFavoritesOperation::update,
          "closed queued action proceeds from confirmed authority through the existing primary lane");
    check(complete(response(203), reply_patch(71)) && application_gif_favorites_state(another).confirmed &&
              !pending(~u64{0}) && !application_frecency_settings_next_wake(),
          "closed queued mutation confirms once and returns to dormant scheduling");
    release();
    remote_changes();
    shared_lane();
    hover_interest();
    discord_form();
    check(bank_owned,
          "authoritative cache owns a measured record group and index commitment");
    dispose(g_app.account_ui, sizeof(AccountUiRuntime));
    g_app.account_ui = nullptr;
    g_app.account = {};
}
} // namespace maicord::gif_favorites_runtime_test

namespace maicord::app_detail {
void application_media_picker_favorites_changed() noexcept {
    ++gif_favorites_runtime_test::callbacks;
    if (gif_favorites_runtime_test::watch_bank) {
        Win32MemoryInformation memory{};
        gif_favorites_runtime_test::callback_before_free |=
            VirtualQuery(gif_favorites_runtime_test::watch_bank, memory.native(), sizeof(memory)) &&
            memory.State == MEM_COMMIT &&
            (!g_app.gif_favorites || g_app.gif_favorites->bank != gif_favorites_runtime_test::watch_bank);
    }
}
} // namespace maicord::app_detail
extern "C" __declspec(noreturn) void WINAPI maicord_application_gif_favorites_runtime_entry() noexcept {
    maicord::gif_favorites_runtime_test::run();
    maicord::test_exit(maicord::gif_favorites_runtime_test::failures, "application GIF Favorites runtime");
}
