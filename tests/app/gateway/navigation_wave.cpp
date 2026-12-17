#include "maicord/app/gateway/chat_state_dispatch.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/guild/channel_reorder.hpp"
#include "maicord/model/guild/folder_edit.hpp"
#include "maicord/protocol/guild/admin.hpp"
#include "maicord/protocol/guild/assets.hpp"
#include "maicord/protocol/guild/folders.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "../../support/test_check.hpp"

namespace maicord::navigation_wave_test {
bool text_is(const u8* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(data), bytes}, expected);
}

struct State {
    GuildRecord guilds[8];
    u16 guild_order[8];
    ChannelRecord channels[16];
    u16 channel_order[16];
    u8 names[4096];
    ChatStateStore store;
};
bool add_guild(State& s, u64 id, const char* name, u64 owner = 1) noexcept {
    return chat_state_store_upsert_guild(&s.store, {id, {name, c_string_length(name)}, GuildMutationKind::create, owner})
        .ok();
}
bool add_channel(State& s, u64 id, u64 guild, u64 parent, u8 type, u32 position, const char* name) noexcept {
    ChannelInput input{id, guild, parent, {name, c_string_length(name)}, position, 0, type};
    input.name_known = true;
    return chat_state_store_upsert_channel(&s.store, input).ok();
}
bool initialize(State& s) noexcept {
    return chat_state_store_initialize(&s.store, {s.guilds, 8}, {s.guild_order, 8}, {s.channels, 16},
                                       {s.channel_order, 16}, {s.names, sizeof(s.names)});
}
void lifecycle_requests() noexcept {
    GuildAdminRequest leave{};
    leave.operation = GuildAdminOperation::guild_leave;
    leave.guild_id = 42;
    auto stray = leave;
    stray.target_id = 7;
    auto unscoped = leave;
    unscoped.guild_id = 0;
    check(!guild_admin_request_valid(stray) && !guild_admin_request_valid(unscoped),
          "leave: needs exactly a guild");

    // Every invite option the official client offers is a valid InviteCreate.
    constexpr u32 expiry[]{1'800, 3'600, 21'600, 43'200, 86'400, 604'800, 0};
    constexpr u32 uses[]{0, 1, 5, 10, 25, 50, 100};
    bool options = true;
    for (u32 e : expiry)
        for (u32 u : uses) {
            const InviteCreate invite{e, u, false, false};
            GuildAdminRequest request{};
            request.operation = GuildAdminOperation::invite_create;
            request.channel_id = 9;
            request.invite = &invite;
            options = options && guild_admin_request_valid(request);
        }
    check(options, "invite: every expiry and use limit in the modal is accepted by the route");
    GuildAdminInvite decoded{};
    u32 scratch[512];
    check(guild_admin_decode_invite(
              utf8_literal(R"({"type":0,"code":"abc123","guild":{"id":"1"},"channel":{"id":"9","name":"general"},)"
                           R"("inviter":{"id":"3"},"uses":0,"max_uses":5,"max_age":3600,"temporary":false,)"
                           R"("created_at":"2026-10-07T10:00:00+00:00","expires_at":"2026-10-07T11:00:00+00:00"})"),
              {scratch, 512}, &decoded)
                  .ok() &&
              utf8_equal({decoded.code, decoded.code_bytes}, utf8_literal("abc123")) && decoded.channel_id == 9 &&
              decoded.max_uses == 5 && decoded.max_age_seconds == 3600 && decoded.expires_at_ms,
          "invite: the create response decodes code, limits and expiry");
    check(!guild_admin_decode_invite(utf8_literal(R"({"code":"bad/code"})"), {scratch, 512}, &decoded).ok() &&
              !guild_admin_decode_invite(utf8_literal(R"({"uses":1})"), {scratch, 512}, &decoded).ok(),
          "invite: a response without a valid code is refused");

    // Create a server: guild_assets prepares the icon like a server icon.
    GuildAssetRequest create{};
    create.operation = GuildAssetOperation::guild_create;
    create.name = utf8_literal("Lab");
    u8 asset_target[128];
    const auto at = guild_asset_write_target(create, {asset_target, sizeof(asset_target)});
    const u8 png[]{1, 2, 3};
    char json[512];
    const u32 plain = guild_asset_body_bytes(create, {}, {});
    const auto written = guild_asset_write_body(create, {}, {}, {reinterpret_cast<u8*>(json), sizeof(json)});
    check(guild_asset_request_valid(create) && at.ok() && text_is(asset_target, at.bytes, utf8_literal("/api/v9/guilds")) &&
              written.ok() && written.bytes == plain &&
              utf8_equal({json, written.bytes},
                         utf8_literal(R"({"name":"Lab","icon":null,"channels":[],"system_channel_id":null,"guild_template_code":"2TffvPucqHkN"})")) &&
              guild_asset_profile(create) == GuildImageProfile::icon && guild_asset_has_image(create.operation) &&
              guild_asset_route(create).major == RestMajorParameter::none,
          "create: POST /guilds with the blank template and a null icon");
    const auto with_icon = guild_asset_write_body(create, {{png, 3}, GuildImageKind::png}, {},
                                                  {reinterpret_cast<u8*>(json), sizeof(json)});
    check(with_icon.ok() &&
              utf8_equal({json, with_icon.bytes},
                         utf8_literal(R"({"name":"Lab","icon":"data:image/png;base64,AQID","channels":[],"system_channel_id":null,"guild_template_code":"2TffvPucqHkN"})")),
          "create: a prepared icon is sent as a data URI");
    auto named_guild = create;
    named_guild.guild_id = 5;
    auto short_name = create;
    short_name.name = utf8_literal("L");
    check(!guild_asset_request_valid(named_guild) && !guild_asset_request_valid(short_name),
          "create: no guild ID and a name of at least two characters");
}

GuildFolderSettings g_settings, g_decoded, g_canonical;
u32 entries_of(const GuildFolderSettings& s, u64* output, u32 capacity) noexcept {
    u32 count = 0;
    for (u32 i = 0; i < s.guild_id_count && count < capacity; ++i) output[count++] = s.guild_ids[i];
    return count;
}
bool folder_is(const GuildFolderSettings& s, u32 index, u64 id, ConstSlice<u64> guilds) noexcept {
    if (index >= s.folder_count) return false;
    const auto& f = s.folders[index];
    if (f.has_id != (id != 0) || (id && f.id != id) || f.guild_count != guilds.count) return false;
    for (u32 g = 0; g < guilds.count; ++g)
        if (s.guild_ids[f.first_guild + g] != guilds[g]) return false;
    return true;
}
void folders() noexcept {
    State s{};
    check(initialize(s) && add_guild(s, 10, "Alpha") && add_guild(s, 20, "Bravo") && add_guild(s, 30, "Charlie") &&
              add_guild(s, 40, "Delta") && add_guild(s, 50, "Echo") && add_guild(s, 60, "Foxtrot"),
          "folders: state fixture");
    // Stored layout: Games{30,40}, 20, folder 9{50,60}; 10 is unlisted.
    auto& in = g_settings;
    in = {};
    in.present = true;
    const u64 ids[]{30, 40, 20, 50, 60};
    copy_bytes(in.guild_ids, ids, sizeof(ids));
    in.guild_id_count = 5;
    in.folders[0] = {7, 0xFF0000, 0, 2, 5, true, true, {'G', 'a', 'm', 'e', 's'}};
    in.folders[1] = {0, 0, 2, 1, 0, false, false, {}};
    in.folders[2] = {9, 0, 3, 2, 0, true, false, {}};
    in.folder_count = 3;
    in.positions[0] = 20;
    in.position_count = 1;
    const u64 alpha[]{10};
    check(guild_folders_canonical(&in, s.store, &g_canonical) == GuildFolderEditError::none &&
              g_canonical.folder_count == 4 && folder_is(g_canonical, 0, 0, {alpha, 1}) &&
              folder_is(g_canonical, 1, 7, {ids, 2}) &&
              folder_is(g_canonical, 2, 0, {ids + 2, 1}) && folder_is(g_canonical, 3, 9, {ids + 3, 2}) &&
              g_canonical.position_count == 1,
          "folders: the canonical layout lists every shown guild, unlisted ones first");

    auto& work = g_settings;
    copy_bytes(&work, &g_canonical, sizeof(work));
    const u64 a1[]{20, 10, 30, 40, 50, 60};
    u64 got[8];
    check(guild_folders_move(&work, {20, false}, {10, false}, GuildFolderDrop::before, 0) == GuildFolderEditError::none &&
              entries_of(work, got, 8) == 6 && bytes_equal(got, a1, sizeof(a1)) && work.folder_count == 4,
          "folders: a guild moves above another top-level guild");
    check(guild_folders_move(&work, {20, false}, {10, false}, GuildFolderDrop::before, 0) ==
              GuildFolderEditError::unchanged,
          "folders: dropping in place changes nothing");
    check(guild_folders_move(&work, {30, false}, {50, false}, GuildFolderDrop::after, 0) == GuildFolderEditError::none &&
              folder_is(work, 2, 7, {ids + 1, 1}) && work.folders[3].guild_count == 3 &&
              work.guild_ids[work.folders[3].first_guild] == 50 && work.guild_ids[work.folders[3].first_guild + 1] == 30,
          "folders: a guild dropped beside a folder member joins that folder");
    check(guild_folders_move(&work, {40, false}, {20, false}, GuildFolderDrop::before, 0) == GuildFolderEditError::none &&
              guild_folders_find_folder(work, 7) == ~0u && work.guild_ids[0] == 40,
          "folders: an emptied folder vanishes");
    const u64 created[]{20, 10};
    u32 bravo = ~0u;
    for (u32 f = 0; f < work.folder_count && bravo == ~0u; ++f)
        if (work.folders[f].guild_count && work.guild_ids[work.folders[f].first_guild] == 20) bravo = f;
    check(guild_folders_move(&work, {10, false}, {20, false}, GuildFolderDrop::combine, 1234) ==
                  GuildFolderEditError::none &&
              guild_folders_find_folder(work, 1234) == bravo && folder_is(work, bravo, 1234, {created, 2}),
          "folders: dropping a guild onto a guild makes a folder there");
    // Combining onto a folder member, folders into folders and folder combines are refused.
    check(guild_folders_move(&work, {40, false}, {30, false}, GuildFolderDrop::combine, 99) ==
                  GuildFolderEditError::input &&
              guild_folders_move(&work, {1234, true}, {9, true}, GuildFolderDrop::combine, 0) ==
                  GuildFolderEditError::input &&
              guild_folders_move(&work, {1234, true}, {50, false}, GuildFolderDrop::before, 0) ==
                  GuildFolderEditError::input &&
              guild_folders_move(&work, {10, false}, {20, false}, GuildFolderDrop::combine, 9) ==
                  GuildFolderEditError::input,
          "folders: moves the official client refuses are refused");
    check(guild_folders_move(&work, {40, false}, {9, true}, GuildFolderDrop::combine, 0) == GuildFolderEditError::none &&
              work.guild_ids[work.folders[guild_folders_find_folder(work, 9)].first_guild +
                             work.folders[guild_folders_find_folder(work, 9)].guild_count - 1] == 40 &&
              guild_folders_move(&work, {9, true}, {1234, true}, GuildFolderDrop::before, 0) ==
                  GuildFolderEditError::none &&
              guild_folders_find_folder(work, 9) == 0 && guild_folders_find_folder(work, 1234) == 1,
          "folders: guilds join folders at the end and folders reorder");
    check(guild_folders_edit(&work, 9, utf8_literal("Friends"), 0x1ABC9C, true) == GuildFolderEditError::none &&
              utf8_equal({work.folders[0].name, work.folders[0].name_bytes}, utf8_literal("Friends")) &&
              work.folders[0].has_color && work.folders[0].color == 0x1ABC9C &&
              guild_folders_edit(&work, 9, utf8_literal("Friends"), kGuildFolderDefaultColor, true) ==
                  GuildFolderEditError::none &&
              !work.folders[0].has_color &&
              guild_folders_edit(&work, 9, utf8_literal("Friends"), 0, false) == GuildFolderEditError::unchanged &&
              guild_folders_edit(&work, 77, {}, 0, false) == GuildFolderEditError::input,
          "folders: names and colours edit; the brand colour means none");
    const u64 fresh = guild_folders_new_id(work, 12345);
    check(fresh && fresh <= 0x7FFFFFFF && guild_folders_find_folder(work, fresh) == ~0u &&
              guild_folders_new_id(work, 12345) == fresh,
          "folders: new folder ids are unused, 31-bit and deterministic per seed");

    static u8 group[kGuildFoldersMaximumGroupBytes];
    const u32 group_bytes = guild_folders_encode(work, {group, sizeof(group)});
    bool same = group_bytes && guild_folders_decode({group, group_bytes}, &g_decoded) == GuildFoldersError::none &&
                g_decoded.folder_count == work.folder_count && g_decoded.guild_id_count == work.guild_id_count &&
                g_decoded.position_count == work.position_count;
    for (u32 f = 0; same && f < work.folder_count; ++f) {
        const auto &x = work.folders[f], &y = g_decoded.folders[f];
        same = x.has_id == y.has_id && x.id == y.id && x.guild_count == y.guild_count &&
               x.has_color == y.has_color && x.color == y.color && x.name_bytes == y.name_bytes &&
               bytes_equal(x.name, y.name, x.name_bytes);
    }
    same = same && bytes_equal(work.guild_ids, g_decoded.guild_ids, work.guild_id_count * 8);
    check(same, "folders: encoding round-trips ids, names, colours and positions");
    // A small layout encodes exactly as the official client's protobuf writer does.
    static GuildFolderSettings tiny;
    tiny = {};
    tiny.present = true;
    tiny.guild_ids[0] = 1;
    tiny.guild_ids[1] = 2;
    tiny.guild_id_count = 2;
    tiny.folders[0] = {5, 0, 0, 1, 1, true, false, {'A'}};
    tiny.folders[1] = {0, 0, 1, 1, 0, false, false, {}};
    tiny.folder_count = 2;
    u8 small[64];
    const u8 expected[]{0x0A, 0x13, 0x0A, 0x08, 1, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x02, 0x08, 0x05, 0x1A, 0x03, 0x0A, 0x01,
                        'A',  0x0A, 0x0A, 0x0A, 0x08, 2, 0, 0, 0, 0, 0, 0, 0};
    const u32 small_bytes = guild_folders_encode(tiny, {small, sizeof(small)});
    check(small_bytes == sizeof(expected) && bytes_equal(small, expected, sizeof(expected)) &&
              !guild_folders_encode(tiny, {small, 10}),
          "folders: the wire bytes match the reference GuildFolders encoding; short output fails");
}

bool position_is(const GuildAdminPosition& p, u64 id, u32 position, bool parent = false, u64 parent_id = 0) noexcept {
    return p.id == id && p.position == position &&
           ((p.flags & guild_admin_position_parent) != 0) == parent && (!parent || p.parent_id == parent_id);
}
void reorder() noexcept {
    State s{};
    // Categories C1 (100, position 0) and C2 (200, position 1); text a (11,
    // uncategorized), b/c (12/13 in C1), d (14 in C2) at guild-wide positions
    // 0-3; voice v1/v2 (15/16 in C1).
    check(initialize(s) && add_guild(s, 1, "Lab") && add_channel(s, 100, 1, 0, 4, 0, "one") &&
              add_channel(s, 200, 1, 0, 4, 1, "two") && add_channel(s, 11, 1, 0, 0, 0, "a") &&
              add_channel(s, 12, 1, 100, 0, 1, "b") && add_channel(s, 13, 1, 100, 0, 2, "c") &&
              add_channel(s, 14, 1, 200, 0, 3, "d") && add_channel(s, 15, 1, 100, 2, 0, "v1") &&
              add_channel(s, 16, 1, 100, 2, 1, "v2"),
          "reorder: channel fixture");
    GuildAdminPosition out[16]{};
    u32 n = channel_reorder_plan(s.store, 13, 12, ChannelReorderDrop::before, {out, 16});
    check(n == 2 && position_is(out[0], 13, 1) && position_is(out[1], 12, 2),
          "reorder: moving within a category sends the official client's position deltas");
    n = channel_reorder_plan(s.store, 14, 100, ChannelReorderDrop::into, {out, 16});
    check(n == 3 && position_is(out[0], 14, 1, true, 100) && position_is(out[1], 12, 2) &&
              position_is(out[2], 13, 3),
          "reorder: dropping onto a category moves the channel to its top");
    n = channel_reorder_plan(s.store, 12, 11, ChannelReorderDrop::after, {out, 16});
    check(n == 1 && position_is(out[0], 12, 1, true, 0),
          "reorder: a channel dropped among uncategorized ones loses its category");
    n = channel_reorder_plan(s.store, 16, 15, ChannelReorderDrop::before, {out, 16});
    check(n == 2 && position_is(out[0], 16, 0) && position_is(out[1], 15, 1),
          "reorder: voice channels order among voice channels");
    n = channel_reorder_plan(s.store, 200, 100, ChannelReorderDrop::before, {out, 16});
    check(n == 2 && position_is(out[0], 200, 0) && position_is(out[1], 100, 1),
          "reorder: categories reorder among categories");
    check(channel_reorder_plan(s.store, 15, 12, ChannelReorderDrop::before, {out, 16}) == ~0u &&
              channel_reorder_plan(s.store, 100, 200, ChannelReorderDrop::into, {out, 16}) == ~0u &&
              channel_reorder_plan(s.store, 12, 100, ChannelReorderDrop::before, {out, 16}) == ~0u &&
              channel_reorder_plan(s.store, 12, 12, ChannelReorderDrop::after, {out, 16}) == ~0u &&
              channel_reorder_plan(s.store, 13, 12, ChannelReorderDrop::before, {out, 1}) == ~0u &&
              !channel_reorder_valid(s.store, 15, 12, ChannelReorderDrop::after) &&
              channel_reorder_valid(s.store, 15, 100, ChannelReorderDrop::into),
          "reorder: groups never mix, categories never nest and short output fails");
    check(channel_reorder_plan(s.store, 12, 13, ChannelReorderDrop::before, {out, 16}) == 0,
          "reorder: a drop in place sends nothing");
}

// Issue #43: a server channel without a read state reads from the member's join (the GUILD_CREATE joined_at), as the
// official client does: a channel whose last message predates the join is not unread and does not light the server.
struct Wire {
    ChatStateStore store;
    GuildRecord guild[1];
    ChannelRecord channels[16];
    RoleRecord roles[4];
    PermissionOverwriteRecord overwrites[8];
    u16 guild_order[1], channel_order[16];
    u8 names[2048];
    u32 structurals[2048];
    char payload[8192];
    bool apply(Utf8View wire) noexcept {
        GatewayEnvelope envelope{};
        GatewayClientEvent event{};
        ConstSlice<u8> output{};
        bool handled = false;
        event.kind = GatewayClientEventKind::dispatch;
        if (!gateway_decode_envelope(wire, {structurals, 2048}, 32, &envelope).ok() ||
            !gateway_client_route_state_dispatch(envelope, {structurals, 2048}, 32, {payload, sizeof(payload)}, 1,
                                                 &event, &output, &handled)
                 .ok() ||
            !handled)
            return false;
        event.dispatch_payload_bytes = output.count;
        return chat_state_apply_gateway_event(&store, event, output, {}).ok();
    }
};
Wire g_joined{};
void join_baseline_gateway() noexcept {
    auto& w = g_joined;
    check(chat_state_store_initialize(&w.store, {w.guild, 1}, {w.guild_order, 1}, {w.channels, 16},
                                      {w.channel_order, 16}, {w.names, sizeof(w.names)}) &&
              chat_state_store_bind_permissions(&w.store, {w.roles, 4}, {w.overwrites, 8}),
          "join baseline: fixture");
    w.store.self_user_id = 1;
    // Both channels date from a day before the join (2026-01-01T00:00:00Z); one was last written a minute before it,
    // the other a minute after.
    check(w.apply(utf8_literal(
              R"({"op":0,"t":"GUILD_CREATE","d":{"id":"7","name":"Guild","owner_id":"2","joined_at":"2026-01-01T00:00:00.000000+00:00",)"
              R"("roles":[{"id":"7","name":"Everyone","permissions":"1024"}],"members":[{"user":{"id":"1"},"roles":[]}],"channels":[)"
              R"({"id":"1455712056115200000","type":0,"name":"old","position":0,"last_message_id":"1456074192322560000","permission_overwrites":[]},)"
              R"({"id":"1455712056115200001","type":0,"name":"new","position":1,"last_message_id":"1456074695639040000","permission_overwrites":[]}]}})")),
          "join baseline: GUILD_CREATE");
    const auto unread = [&](u64 id) noexcept {
        const auto* channel = chat_state_store_find_channel(w.store, id);
        return channel && chat_state_store_channel_unread(w.store, *channel);
    };
    const auto* guild = chat_state_store_find_guild(w.store, 7);
    check(guild && guild->joined_seconds == 1'767'225'600 && !unread(1455712056115200000ull) &&
              unread(1455712056115200001ull) && guild->unread_channels == 1,
          "join baseline: only the channel written after the join is unread");
}

// Issue #42: a channel's own mute dims it and hides its unread, in its row and toward its server, while a mention
// still counts. A muted category's or server's channels keep their rows' unread, as in the official client, but none
// counts toward the server; a channel whose unread setting is mentions only shows none either.
Wire g_muted{};
void muted_unread() noexcept {
    auto& w = g_muted;
    check(chat_state_store_initialize(&w.store, {w.guild, 1}, {w.guild_order, 1}, {w.channels, 16},
                                      {w.channel_order, 16}, {w.names, sizeof(w.names)}) &&
              chat_state_store_bind_permissions(&w.store, {w.roles, 4}, {w.overwrites, 8}),
          "muted unread: fixture");
    w.store.self_user_id = 1;
    // A category (10) holding 11, and the top-level 12 and 13, each last written a minute after the join.
    check(w.apply(utf8_literal(
              R"({"op":0,"t":"GUILD_CREATE","d":{"id":"7","name":"Guild","owner_id":"2","joined_at":"2026-01-01T00:00:00.000000+00:00",)"
              R"("roles":[{"id":"7","name":"Everyone","permissions":"1024"}],"members":[{"user":{"id":"1"},"roles":[]}],"channels":[)"
              R"({"id":"10","type":4,"name":"category","position":0,"permission_overwrites":[]},)"
              R"({"id":"11","type":0,"name":"inside","parent_id":"10","position":0,"last_message_id":"1456074695639040000","permission_overwrites":[]},)"
              R"({"id":"12","type":0,"name":"own","position":1,"last_message_id":"1456074695639040000","permission_overwrites":[]},)"
              R"({"id":"13","type":0,"name":"plain","position":2,"last_message_id":"1456074695639040000","permission_overwrites":[]}]}})")),
          "muted unread: GUILD_CREATE");
    const auto* guild = chat_state_store_find_guild(w.store, 7);
    const auto row = [&](u64 id) noexcept {
        return chat_state_store_channel_listed_unread(w.store, *chat_state_store_find_channel(w.store, id));
    };
    check(guild && guild->unread_channels == 3 && row(11) && row(12) && row(13), "muted unread: all three unread");
    chat_state_store_set_channel_mute(&w.store, 12, true, true);
    chat_state_store_set_channel_mute(&w.store, 11, true, false);
    check(guild->unread_channels == 1 && row(11) && !row(12) && row(13),
          "muted unread: an own mute leaves the row and the server, a category mute only the server");
    check(chat_state_store_note_message(&w.store, 12, 1456074695639040001ull, 2, true, false) &&
              guild->unread_channels == 2 && guild->mention_count == 1,
          "muted unread: a mention in a muted channel counts toward the server");
    chat_state_store_set_guild_mute(&w.store, 7, true);
    chat_state_store_set_channel_mute(&w.store, 13, true, false);
    check(guild->unread_channels == 1 && guild->mention_count == 1 && row(13),
          "muted unread: a muted server's channel keeps its row's unread, not the server's");
    chat_state_store_set_guild_mute(&w.store, 7, false);
    chat_state_store_set_channel_mute(&w.store, 13, false, false, true);
    check(guild->unread_channels == 1 && !row(13), "muted unread: an unread setting of mentions only shows none");
}

void run() noexcept {
    join_baseline_gateway();
    muted_unread();
    lifecycle_requests();
    folders();
    reorder();
}
} // namespace maicord::navigation_wave_test

extern "C" __declspec(noreturn) void WINAPI maicord_navigation_wave_entry() noexcept {
    maicord::navigation_wave_test::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
