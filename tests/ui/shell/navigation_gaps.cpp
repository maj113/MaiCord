// The guild folder layout of the user settings protobuf (decode and READY publication), invite links, requests and
// responses, and a READY after an idle reconnect that once showed blank rail tiles for unavailable servers.
#include "maicord/app/gateway/chat_state_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/gateway/guild_folders.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/protocol/guild/folders.hpp"
#include "maicord/protocol/guild/invite.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/shell/navigation_view.hpp"
#include "maicord/ui/guild/rail_scene.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord::navigation_gaps_test {
// ---- guild folders -------------------------------------------------------
struct Writer {
    u8 data[1024];
    u32 used;
    void byte(u8 value) noexcept { data[used++] = value; }
    void varint(u64 value) noexcept {
        do {
            byte(static_cast<u8>((value & 127) | (value > 127 ? 128 : 0)));
            value >>= 7;
        } while (value);
    }
    void tag(u32 field, u32 type) noexcept { varint(field << 3 | type); }
    void fixed64(u64 value) noexcept {
        for (u32 i = 0; i < 8; ++i) byte(static_cast<u8>(value >> (i * 8)));
    }
    void bytes(u32 field, const Writer& nested) noexcept {
        tag(field, 2);
        varint(nested.used);
        for (u32 i = 0; i < nested.used; ++i) byte(nested.data[i]);
    }
    void text(u32 field, Utf8View value) noexcept {
        tag(field, 2);
        varint(value.bytes);
        for (u32 i = 0; i < value.bytes; ++i) byte(static_cast<u8>(value.data[i]));
    }
    void wrapped(u32 field, u64 value) noexcept {
        Writer w{};
        w.tag(1, 0);
        w.varint(value);
        bytes(field, w);
    }
};
Writer folder_fixture() noexcept {
    Writer a{}, ids{}, name{}, b{}, c{}, cids{}, positions{}, unknown{}, group{};
    ids.fixed64(30);
    ids.fixed64(40);
    a.bytes(1, ids);
    a.wrapped(2, 7);
    name.text(1, utf8_literal("Games"));
    a.bytes(3, name);
    a.wrapped(4, 0xFF0000);
    a.tag(9, 0); // unknown folder field
    a.varint(5);
    b.tag(1, 1); // unpacked single guild id without a folder id
    b.fixed64(20);
    cids.fixed64(50);
    cids.fixed64(60);
    c.bytes(1, cids);
    c.wrapped(2, 9);
    c.wrapped(4, kGuildFolderDefaultColor);
    group.bytes(1, a);
    group.bytes(1, b);
    group.bytes(1, c);
    positions.fixed64(20);
    positions.fixed64(30);
    group.bytes(2, positions);
    unknown.text(1, utf8_literal("future"));
    group.bytes(7, unknown);
    return group;
}

struct State {
    GuildRecord guilds[8];
    u16 guild_order[8];
    ChannelRecord channels[8];
    u16 channel_order[8];
    u8 names[2048];
    ChatStateStore store;
};
bool state(State& s, ConstSlice<u64> ids) noexcept {
    if (!chat_state_store_initialize(&s.store, {s.guilds, 8}, {s.guild_order, 8}, {s.channels, 8},
                                        {s.channel_order, 8}, {s.names, 2048}))
        return false;
    const char* names[] = {"Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel"};
    for (u32 i = 0; i < ids.count; ++i) {
        GuildInput input{ids[i], {names[i], c_string_length(names[i])}, GuildMutationKind::create, 1};
        if (!chat_state_store_upsert_guild(&s.store, input).ok()) return false;
    }
    return true;
}

void guild_folders() noexcept {
    const auto group = folder_fixture();
    Writer settings{}, versions{}, status{};
    versions.tag(1, 0);
    versions.varint(3);
    settings.bytes(1, versions);
    settings.bytes(kGuildFoldersSettingsField, group);
    status.text(1, utf8_literal("online"));
    settings.bytes(11, status);
    char encoded[2048];
    const auto base64 = base64_encode({settings.data, settings.used}, {encoded, sizeof(encoded)});
    u8 extracted[1024];
    u32 bytes = 0;
    bool present = false;
    check(base64.ok() &&
              guild_folders_extract_base64({encoded, base64.bytes}, {extracted, sizeof(extracted)}, &bytes, &present) ==
                  GuildFoldersError::none &&
              present && bytes == group.used && bytes_equal(extracted, group.data, bytes),
          "field 14 is extracted verbatim, unknown nested fields included");
    // {1: 3} only; then a truncated field 14.
    check(guild_folders_extract_base64(utf8_literal("CAM="), {extracted, sizeof(extracted)}, &bytes, &present) ==
                  GuildFoldersError::none &&
              !present && !bytes,
          "absent folders report not present");
    check(guild_folders_extract_base64(utf8_literal("chAKAg=="), {extracted, sizeof(extracted)}, &bytes,
                                       &present) == GuildFoldersError::protobuf,
          "truncated settings are rejected");

    static GuildFolderSettings decoded;
    check(guild_folders_decode({group.data, group.used}, &decoded) == GuildFoldersError::none && decoded.present &&
              decoded.folder_count == 3 && decoded.guild_id_count == 5 && decoded.position_count == 2,
          "folders, guild ids and positions decode");
    const auto& a = decoded.folders[0];
    const auto& b = decoded.folders[1];
    const auto& c = decoded.folders[2];
    check(a.has_id && a.id == 7 && a.has_color && a.color == 0xFF0000 && a.guild_count == 2 &&
              utf8_equal({a.name, a.name_bytes}, utf8_literal("Games")) && decoded.guild_ids[a.first_guild] == 30,
          "folder wrappers decode id, name and colour");
    check(!b.has_id && b.guild_count == 1 && decoded.guild_ids[b.first_guild] == 20 && c.has_id && !c.has_color,
          "unpacked ids decode and the brand colour means no colour");
    // A malformed known field rejects the group without touching output.
    Writer bad{}, bad_folder{};
    bad_folder.tag(2, 0); // id must be a wrapper message
    bad_folder.varint(1);
    bad.bytes(1, bad_folder);
    const u32 before = decoded.folder_count;
    check(guild_folders_decode({bad.data, bad.used}, &decoded) == GuildFoldersError::protobuf &&
              decoded.folder_count == before && decoded.folders[0].id == 7,
          "malformed folders leave the previous layout untouched");
    Writer odd{}, odd_folder{};
    odd_folder.tag(1, 2);
    odd_folder.varint(5); // packed fixed64 length not a multiple of 8
    for (u32 i = 0; i < 5; ++i) odd_folder.byte(0);
    odd.bytes(1, odd_folder);
    check(guild_folders_decode({odd.data, odd.used}, &decoded) == GuildFoldersError::protobuf,
          "packed ids must hold whole fixed64 values");
}

// ---- READY after an idle reconnect ----------------------------------------
// A READY that names servers only as unavailable, and sends no data for them, adds no rail row: after an idle
// reconnect the touch rail showed four blank tiles above the account's four servers. The official client lists only
// the servers whose data came (GuildStore) and counts the others apart.
void ready_unavailable() noexcept {
    State s{};
    const u64 listed[] = {10, 20, 30, 40, 71, 72, 73, 74};
    check(state(s, {listed, 4}), "idle READY: the account holds four servers");
    s.store.self_user_id = 1;
    // The account's layout: each server its own folder without an id, as Discord sends it.
    static GuildFolderSettings layout;
    layout = {};
    layout.present = true;
    for (u32 i = 0; i < 4; ++i) {
        layout.guild_ids[i] = listed[i];
        layout.folders[i].first_guild = static_cast<u16>(i);
        layout.folders[i].guild_count = 1;
    }
    layout.folder_count = layout.guild_id_count = 4;
    GuildViewRow guild_rows[16]{};
    ChannelViewRow channel_rows[8]{};
    u16 sorting[8]{};
    u8 visible[8]{};
    ChannelSortKey keys[8]{};
    NavigationView view{};
    check(navigation_view_initialize(&view, {guild_rows, 16}, {channel_rows, 8}, {sorting, 8}, {visible, 8},
                                     {keys, 8}),
          "idle READY: navigation view");
    view.guild_folders = &layout;
    // The rail lists the four servers in the layout's order, each with the name its tile shows.
    const auto four_servers = [&]() noexcept {
        if (!navigation_view_rebuild(&view, s.store).ok() || view.guild_count != 4) return false;
        for (u32 i = 0; i < 4; ++i) {
            const GuildRecord* guild = chat_state_store_find_guild(s.store, guild_rows[i].id);
            if (guild_rows[i].id != listed[i] || !guild || !chat_state_store_guild_name(s.store, *guild).bytes)
                return false;
        }
        return true;
    };
    u8 payload[sizeof(listed)];
    for (u32 i = 0; i < 8; ++i) byte_store_le64(payload + i * 8, listed[i]);
    GatewayClientEvent ready{};
    ready.kind = GatewayClientEventKind::ready;
    ready.state.id = 1;
    ready.state.fields = gateway_client_state_field_id;
    ready.state.record_count = 8;
    ready.dispatch_payload_bytes = sizeof(payload);
    // READY's record of a server it lists as unavailable.
    GatewayClientEvent unavailable{};
    unavailable.kind = GatewayClientEventKind::dispatch;
    unavailable.dispatch_kind = GatewayClientDispatchKind::guild_create;
    unavailable.state.unavailable = true;
    unavailable.state.fields =
        static_cast<u16>(gateway_client_state_field_id | gateway_client_state_field_unavailable);
    u64 scratch[8];
    const auto apply_ready = [&]() noexcept {
        bool applied = chat_state_apply_gateway_event(&s.store, ready, {payload, sizeof(payload)}, {scratch, 8}).ok();
        for (u32 i = 4; i < 8; ++i) {
            unavailable.state.id = listed[i];
            applied = applied && chat_state_apply_gateway_event(&s.store, unavailable, {}, {scratch, 8}).ok();
        }
        return applied && s.store.guild_count == 8;
    };
    GuildRailScene rail{};
    GuildRailRowWidget rail_rows[16]{};
    UiWidget rail_widgets[24]{};
    UiLayoutNode rail_nodes[24]{};
    check(guild_rail_scene_initialize(&rail, {rail_rows, 16}, {rail_widgets, 24}, {rail_nodes, 24}),
          "idle READY: rail scene");
#if defined(MAICORD_ACCOUNT_IMAGE)
    // Android: the stores hold the account image, so READY is a diff and the four servers keep their records.
    chat_state_apply_ready_as_diff(true);
    check(apply_ready() && four_servers() && guild_rail_scene_update(&rail, &view, {0, 0, 64, 900}, 0).ok() &&
              rail.count == 4 && rail.rows[0].view.id == 10,
          "idle READY: servers READY names only as unavailable take no rail row over the stores' servers");
    chat_state_apply_ready_as_diff(false);
#endif
    // A READY over empty stores: the four servers' data comes, the other four stay unavailable.
    bool loaded = apply_ready();
    for (u32 i = 0; i < 4; ++i) {
        const char* names[] = {"Alpha", "Bravo", "Charlie", "Delta"};
        loaded = loaded && chat_state_store_upsert_guild(&s.store, {listed[i], {names[i], c_string_length(names[i])},
                                                                    GuildMutationKind::create, 1})
                               .ok();
    }
    check(loaded && four_servers() && guild_rail_scene_update(&rail, &view, {0, 0, 64, 900}, 0).ok() && rail.count == 4,
          "idle READY: a fresh READY lists only the servers whose data came");
    check(chat_state_store_upsert_guild(&s.store, {71, utf8_literal("India"), GuildMutationKind::create, 1}).ok() &&
              navigation_view_rebuild(&view, s.store).ok() && view.guild_count == 5 && guild_rows[0].id == 71 &&
              guild_rows[1].id == 10,
          "idle READY: a server's tile comes with its data, above the layout as a new server's");
    check(chat_state_store_remove_guild(&s.store, 20, true) && navigation_view_rebuild(&view, s.store).ok() &&
              view.guild_count == 5 && guild_rows[2].id == 20 && guild_rows[2].unavailable,
          "idle READY: a loaded server that goes unavailable keeps its tile");
}

// ---- invites -------------------------------------------------------------
bool invite(Utf8View url, Utf8View code) noexcept {
    InviteLink link{};
    return message_markdown_invite_link(url, &link) && utf8_equal({link.code, link.code_bytes}, code);
}
void invites() noexcept {
    check(invite(utf8_literal("https://discord.gg/abc-DEF9"), utf8_literal("abc-DEF9")) &&
              invite(utf8_literal("https://discord.com/invite/xyz"), utf8_literal("xyz")) &&
              invite(utf8_literal("http://discordapp.com/invite/xyz/"), utf8_literal("xyz")) &&
              invite(utf8_literal("https://www.discord.gg/q1?event=5"), utf8_literal("q1")) &&
              invite(utf8_literal("https://ptb.discord.com/invite/aa#x"), utf8_literal("aa")) &&
              invite(utf8_literal("HTTPS://Discord.GG/Case"), utf8_literal("Case")),
          "invite hosts, paths, query and case variants are recognised");
    InviteLink link{};
    check(!message_markdown_invite_link(utf8_literal("https://discord.com/channels/1/2/3"), &link) &&
              !message_markdown_invite_link(utf8_literal("https://discord.gg/"), &link) &&
              !message_markdown_invite_link(utf8_literal("https://discord.gg/a/b"), &link) &&
              !message_markdown_invite_link(utf8_literal("https://evil.com/invite/abc"), &link) &&
              !message_markdown_invite_link(utf8_literal("https://discord.gg.evil.com/abc"), &link) &&
              !message_markdown_invite_link(utf8_literal("discord.gg/abc"), &link) &&
              !message_markdown_invite_link(utf8_literal("https://discord.gg/a_b"), &link),
          "non-invite links and look-alike hosts are rejected");
    InviteLink found[kInviteLinksPerMessage + 2]{};
    const u32 count = message_markdown_find_invites(
        utf8_literal("join https://discord.gg/one, or (https://discord.com/invite/two) and https://discord.gg/one "
                     "but not https://discord.gg/bad\\x or xhttps://discord.gg/no"),
        {found, kInviteLinksPerMessage + 2});
    check(count == 2 && utf8_equal({found[0].code, found[0].code_bytes}, utf8_literal("one")) &&
              utf8_equal({found[1].code, found[1].code_bytes}, utf8_literal("two")) && found[0].source_offset == 5,
          "content scanning dedupes codes and skips backslashes and glued prefixes");
    char many[1024];
    u32 used = 0;
    for (u32 i = 0; i < 12; ++i) {
        const char text[] = "https://discord.gg/c";
        copy_bytes(many + used, text, sizeof(text) - 1);
        used += sizeof(text) - 1;
        many[used++] = static_cast<char>('a' + i);
        many[used++] = ' ';
    }
    check(message_markdown_find_invites({many, used}, {found, kInviteLinksPerMessage + 2}) ==
              kInviteLinksPerMessage,
          "at most ten invite codes are taken per message");

    // Capture the submissions the module would send.
    GuildInviteRequest request{};
    copy_bytes(request.code, "abc-1", 5);
    request.code_bytes = 5;
    u8 target[kGuildInviteMaximumTargetBytes], body[kGuildInviteMaximumBodyBytes];
    auto written = guild_invite_write_request(request, {target, sizeof(target)}, {body, sizeof(body)});
    check(written.ok() && written.method == RestMethod::get && !written.body_bytes &&
              utf8_equal({reinterpret_cast<char*>(target), written.target_bytes},
                         utf8_literal("/api/v9/invites/abc-1?with_counts=true&with_expiration=true")),
          "resolve requests counts and expiration");
    request.operation = GuildInviteOperation::accept;
    written = guild_invite_write_request(request, {target, sizeof(target)}, {body, sizeof(body)});
    check(written.ok() && written.method == RestMethod::post && written.body_bytes == 2 &&
              body[0] == '{' && body[1] == '}' && written.route_id == kGuildInviteAcceptRouteId &&
              utf8_equal({reinterpret_cast<char*>(target), written.target_bytes}, utf8_literal("/api/v9/invites/abc-1")),
          "accept posts an empty object to the invite route");
    request.code[2] = '/';
    check(!guild_invite_request_valid(request) &&
              !guild_invite_write_request(request, {target, sizeof(target)}, {body, sizeof(body)}).ok(),
          "path characters in codes are rejected before submission");

    static u32 scratch[4096];
    GuildInvite decoded{};
    const auto ok = guild_invite_decode_response(
        200,
        utf8_literal(R"({"type":0,"code":"abc","guild":{"id":"55","name":"Café club","icon":"a_1f"},)"
                     R"("channel":{"id":"66","name":"general","type":0},"approximate_member_count":1234,)"
                     R"("approximate_presence_count":56,"expires_at":null})"),
        {scratch, 4096}, &decoded);
    check(ok == GuildInviteOutcome::resolved && decoded.guild_id == 55 && decoded.channel_id == 66 &&
              decoded.member_count == 1234 && decoded.presence_count == 56 && decoded.counts_known &&
              utf8_equal({decoded.name, decoded.name_bytes}, utf8_literal("Caf\xC3\xA9 club")) &&
              utf8_equal({decoded.icon, decoded.icon_bytes}, utf8_literal("a_1f")),
          "resolved invites decode guild, channel and counts");
    check(guild_invite_decode_response(404, utf8_literal(R"({"message":"Unknown Invite","code":10006})"),
                                       {scratch, 4096}, &decoded) == GuildInviteOutcome::unknown &&
              guild_invite_decode_response(400, utf8_literal(R"({"captcha_key":["captcha-required"],"captcha_sitekey":"s"})"),
                                           {scratch, 4096}, &decoded) == GuildInviteOutcome::captcha &&
              guild_invite_decode_response(403, utf8_literal(R"({"message":"banned","code":40007})"), {scratch, 4096},
                                           &decoded) == GuildInviteOutcome::banned &&
              guild_invite_decode_response(429, {}, {scratch, 4096}, &decoded) == GuildInviteOutcome::rate_limited &&
              guild_invite_decode_response(200, utf8_literal(R"({"code":"x"})"), {scratch, 4096}, &decoded) ==
                  GuildInviteOutcome::malformed &&
              decoded.guild_id == 55,
          "invite failures classify without replacing the last decoded invite");
}

// ---- READY folder publication ---------------------------------------------
struct Published {
    GatewayClientEvent event;
    u8 payload[1024];
    u32 bytes, count;
};
bool capture(void* context, const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    auto& p = *static_cast<Published*>(context);
    p.event = event;
    p.bytes = payload.count;
    copy_bytes(p.payload, payload.data, payload.count);
    ++p.count;
    return true;
}
void folder_publication() noexcept {
    const auto group = folder_fixture();
    Writer settings{};
    settings.bytes(kGuildFoldersSettingsField, group);
    char json[2048];
    json[0] = '"';
    const auto encoded = base64_encode({settings.data, settings.used}, {json + 1, sizeof(json) - 2});
    json[encoded.bytes + 1] = '"';
    JsonValue value{};
    value.kind = JsonValueKind::string;
    value.source = {json, encoded.bytes + 2};
    static char storage[kGatewayClientDispatchPayloadCapacity];
    static Published published;
    published = {};
    gateway_client_publish_guild_folders(value, false, {storage, sizeof(storage)}, 9, true, 5, capture, &published);
    check(published.count == 1 && published.event.dispatch_kind == GatewayClientDispatchKind::guild_folders &&
              published.bytes == group.used && bytes_equal(published.payload, group.data, group.used),
          "READY publishes the verbatim folder group");
    Writer empty{};
    empty.tag(1, 0);
    empty.varint(1);
    const auto none = base64_encode({empty.data, empty.used}, {json + 1, sizeof(json) - 2});
    json[none.bytes + 1] = '"';
    value.source = {json, none.bytes + 2};
    published = {};
    gateway_client_publish_guild_folders(value, true, {storage, sizeof(storage)}, 10, true, 5, capture, &published);
    check(!published.count, "partial updates without folders publish nothing");
    gateway_client_publish_guild_folders(value, false, {storage, sizeof(storage)}, 11, true, 5, capture, &published);
    check(published.count == 1 && !published.bytes, "full updates without folders clear the layout");
}

void run() noexcept {
    guild_folders();
    ready_unavailable();
    invites();
    folder_publication();
}
} // namespace maicord::navigation_gaps_test

extern "C" __declspec(noreturn) void WINAPI maicord_navigation_gaps_entry() noexcept {
    maicord::navigation_gaps_test::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
