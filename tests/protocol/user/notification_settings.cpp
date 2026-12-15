#include "maicord/protocol/user/guild_settings.hpp"
#include "maicord/protocol/user/self_status_settings.hpp"
#include "maicord/protocol/gateway/presence.hpp"
#include "maicord/protocol/messages/history.hpp"
#include "maicord/core/memory.hpp"
#include "../../support/test_check.hpp"
#include "maicord/protocol/user/notification_settings.hpp"
#include "maicord/protocol/encoding/base64.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
struct Written {
    char target[kUserGuildSettingsMaximumTargetBytes];
    char body[kUserGuildSettingsMaximumBodyBytes];
    UserGuildSettingsWriteResult result;
};
Written write(const UserGuildSettingsPatch& patch) noexcept {
    Written w{};
    w.result = user_guild_settings_write(patch, {reinterpret_cast<u8*>(w.target), sizeof(w.target)},
                                         {reinterpret_cast<u8*>(w.body), sizeof(w.body)});
    return w;
}
bool equals(const char* data, u32 bytes, Utf8View expected) noexcept {
    return bytes == expected.bytes && bytes_equal(data, expected.data, bytes);
}
bool request(const Written& w, Utf8View target, Utf8View body) noexcept {
    return w.result.ok && equals(w.target, w.result.target_bytes, target) &&
           equals(w.body, w.result.body_bytes, body);
}

void guild_settings_bodies(Check check) noexcept {
    // 2026-10-06T12:00:00Z plus one hour.
    constexpr u64 now = 1'791'288'000'000ull;
    UserGuildSettingsPatch mute{10, 0, user_guild_settings_mute_end(3600, now), 3600, user_guild_settings_muted};
    mute.muted = true;
    check(request(write(mute), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"muted\":true,\"mute_config\":{\"selected_time_window\":3600,"
                               "\"end_time\":\"2026-10-06T13:00:00+00:00\"}}}}")),
          "guild settings: server mute for one hour goes through the bulk guild route");
    UserGuildSettingsPatch forever{10, 20, 0, -1, user_guild_settings_muted};
    forever.muted = true;
    check(request(write(forever), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"channel_overrides\":{\"20\":{\"muted\":true,\"mute_config\":"
                               "{\"selected_time_window\":-1,\"end_time\":null}}}}}}")),
          "guild settings: channel mute until turned back on carries only that channel");
    UserGuildSettingsPatch dm{0, 30, 0, 0, user_guild_settings_muted | user_guild_settings_level};
    dm.level = MessageNotificationLevel::mentions;
    check(request(write(dm), utf8_literal("/api/v9/users/@me/guilds/@me/settings"),
                  utf8_literal("{\"channel_overrides\":{\"30\":{\"muted\":false,\"message_notifications\":1}}}")),
          "guild settings: direct message override uses the @me route with a plain partial");
    UserGuildSettingsPatch level{10, 0, 0, 0,
                                 user_guild_settings_level | user_guild_settings_suppress_everyone |
                                     user_guild_settings_suppress_roles};
    level.level = MessageNotificationLevel::none;
    level.suppress_everyone = true;
    check(request(write(level), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"message_notifications\":2,\"suppress_everyone\":true,"
                               "\"suppress_roles\":false}}}")),
          "guild settings: level and suppression toggles serialize as numbers and booleans");
    // The touch Notification Settings page's switches: Suppress Highlights (notify_highlights 1, DISABLED; 2 turns
    // them back on), Mute New Events and Mobile Push Notifications.
    UserGuildSettingsPatch page{10, 0, 0, 0,
                                user_guild_settings_mobile_push | user_guild_settings_highlights |
                                    user_guild_settings_mute_events};
    page.notify_highlights = 1;
    page.mute_scheduled_events = true;
    check(request(write(page), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"mobile_push\":false,\"notify_highlights\":1,"
                               "\"mute_scheduled_events\":true}}}")),
          "guild settings: mobile push, highlights and new events serialize as booleans and the highlight level");
    UserGuildSettingsPatch odd = page;
    odd.notify_highlights = 3;
    check(!write(odd).result.ok, "guild settings: highlight levels above 2 are rejected");
    odd = page;
    odd.channel_id = 20;
    check(!write(odd).result.ok, "guild settings: mobile push, highlights and new events are server fields");
    MessageNotificationSetting before{};
    const auto switched = user_guild_settings_project(before, page);
    check(!switched.mobile_push && switched.notify_highlights == 1 && switched.mute_scheduled_events &&
              (switched.fields & notification_mobile_push) && (switched.fields & notification_highlights) &&
              (switched.fields & notification_mute_events),
          "guild settings: the page's switches project before the server confirms them");
    UserGuildSettingsPatch inherit{10, 20, 0, 0, user_guild_settings_level};
    inherit.level = MessageNotificationLevel::inherit;
    check(request(write(inherit), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"channel_overrides\":{\"20\":{\"message_notifications\":3}}}}}")),
          "guild settings: a channel returning to the server default sends 3");
    UserGuildSettingsPatch invalid = inherit;
    invalid.channel_id = 0;
    check(!write(invalid).result.ok, "guild settings: guild level cannot inherit");
    invalid = {0, 0, 0, 0, user_guild_settings_muted};
    check(!write(invalid).result.ok, "guild settings: direct messages need a channel");
    invalid = {10, 20, 0, 0, user_guild_settings_suppress_roles};
    check(!write(invalid).result.ok, "guild settings: suppression is a server field");
    invalid = {10, 0, now, 1234, user_guild_settings_muted, MessageNotificationLevel::all, true};
    check(!write(invalid).result.ok, "guild settings: unknown mute windows are rejected");
    // Browse Channels: the first follow turns opt-in on with the channel in one body, later follows save together.
    UserGuildSettingsPatch first{10, 0, 0, 0, user_guild_settings_flags};
    first.flags = kUserGuildOptInChannelsOn;
    first.batch_count = 1;
    first.batch_channels[0] = 20;
    first.batch_flags[0] = kUserChannelOptInEnabled;
    check(request(write(first), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"channel_overrides\":{\"20\":{\"flags\":4096}},\"flags\":16384}}}")),
          "guild settings: the first follow carries the channel flags before the server's opt-in flags");
    UserGuildSettingsPatch follows{10};
    follows.batch_count = 2;
    follows.batch_channels[0] = 20;
    follows.batch_flags[0] = 0;
    follows.batch_channels[1] = 21;
    follows.batch_flags[1] = kUserChannelOptInEnabled;
    check(request(write(follows), utf8_literal("/api/v9/users/@me/guilds/settings"),
                  utf8_literal("{\"guilds\":{\"10\":{\"channel_overrides\":{\"20\":{\"flags\":0},\"21\":"
                               "{\"flags\":4096}}}}}")),
          "guild settings: follows of several channels save in one body");
    UserGuildSettingsPatch misplaced = follows;
    misplaced.channel_id = 22;
    check(!write(misplaced).result.ok && !write(UserGuildSettingsPatch{10}).result.ok,
          "guild settings: channel flags ride only on a server patch, and an empty patch writes nothing");

    MessageNotificationSetting current{};
    current.level = MessageNotificationLevel::all;
    const auto projected = user_guild_settings_project(current, mute);
    check(projected.muted && projected.mute_end_ms == now + 3'600'000 && (projected.fields & notification_mute_end) &&
              !message_notification_muted(projected, now + 3'600'001) && message_notification_muted(projected, now),
          "guild settings: projected mute expires at its end time");
    UserGuildSettingsPatch unmute{10, 0, 0, 0, user_guild_settings_muted};
    const auto cleared = user_guild_settings_project(projected, unmute);
    check(!cleared.muted && !cleared.mute_end_ms, "guild settings: unmute clears the end time");
}

void mute_queries(Check check) noexcept {
    MessageNotificationGuildSetting guilds[2]{};
    MessageNotificationOverride overrides[3]{};
    MessageNotificationThreadSetting threads[1]{};
    MessageNotificationStore store{};
    message_notifications_initialize(&store, {guilds, 2}, {overrides, 3}, {threads, 1});
    MessageNotificationGuildSetting entry{10, {5000, 0, notification_muted | notification_mute_end,
                                               MessageNotificationLevel::all, true}};
    MessageNotificationOverride channel{10, 20, {9000, 0, notification_muted | notification_mute_end,
                                                 MessageNotificationLevel::inherit, true}};
    check(message_notifications_apply_settings(&store, {&entry, 1}, {&channel, 1}, true, 0) ==
              MessageNotificationApplyError::none,
          "mute queries: timed guild and channel mutes apply");
    check(message_notifications_guild_muted(store, 10, 4000) && !message_notifications_guild_muted(store, 10, 5001) &&
              message_notifications_override_muted(store, 10, 20, 8000) &&
              !message_notifications_override_muted(store, 10, 21, 8000),
          "mute queries: guild and override mutes end at their expiry");
    check(message_notifications_next_mute_expiry(store, 1000) == 5000 &&
              message_notifications_next_mute_expiry(store, 6000) == 9000 &&
              !message_notifications_next_mute_expiry(store, 9001),
          "mute queries: next expiry timer walks forward through scopes");
}

void custom_status_codec(Check check) noexcept {
    // Status group: status "dnd", show_current_game wrapper, an unknown field 9 and an old custom status.
    const u8 group[] = {0x0a, 5,    0x0a, 3,    'd', 'n', 'd', 0x1a, 2, 8, 1, 0x48, 7,
                        0x12, 4,    0x0a, 2,    'h', 'i'};
    SelfCustomStatus read{};
    check(self_status_settings_read_custom({group, sizeof(group)}, &read) && read.present && read.text_bytes == 2 &&
              read.text[0] == 'h' && self_custom_status_active(read, 1),
          "custom status: field 2 reads from the status group");
    SelfCustomStatus next{};
    next.present = true;
    copy_bytes(next.text, "Out to lunch", 12);
    next.text_bytes = 12;
    copy_bytes(next.emoji_name, "\xF0\x9F\x8D\x94", 4);
    next.emoji_name_bytes = 4;
    next.expires_at_ms = 0x0102030405060708ull;
    next.created_at_ms = 0x1112131415161718ull;
    u8 proto[1024]{};
    const auto written = self_status_settings_write_custom({group, sizeof(group)}, &next, {proto, sizeof(proto)});
    const u32 bytes = written.ok() ? written.bytes : 0;
    const u8 expected_prefix[] = {0x0a, 5, 0x0a, 3, 'd', 'n', 'd', 0x1a, 2, 8, 1, 0x48, 7, 0x12};
    bool prefix = bytes > sizeof(expected_prefix);
    for (u32 i = 0; prefix && i < sizeof(expected_prefix); ++i) prefix = proto[i] == expected_prefix[i];
    SelfCustomStatus round{};
    check(prefix && self_status_settings_read_custom({proto, bytes}, &round) && self_custom_status_equal(round, next),
          "custom status: the group keeps status, game and unknown fields and replaces the custom status");
    const auto cleared = self_status_settings_write_custom({group, sizeof(group)}, nullptr, {proto, sizeof(proto)});
    check(cleared.ok() && cleared.bytes == 13 && self_status_settings_read_custom({proto, 13}, &round) &&
              !round.present,
          "custom status: clearing drops only field 2");
    SelfCustomStatus expiring = next;
    expiring.expires_at_ms = 5000;
    check(self_custom_status_active(expiring, 4999) && !self_custom_status_active(expiring, 5000),
          "custom status: expiry hides the status");
    SelfCustomStatus empty{};
    empty.present = true;
    check(!self_custom_status_active(empty, 0), "custom status: an empty status is not shown");
    SelfCustomStatus built{};
    check(self_custom_status_build(utf8_literal(" <a:party:123> "), utf8_literal("  Lunch "),
                                   SelfCustomStatusClear::hour_1, 1000, 0, &built) &&
              built.emoji_id == 123 && built.emoji_name_bytes == 5 && built.text_bytes == 5 &&
              built.expires_at_ms == 3'601'000 && built.created_at_ms == 1000,
          "custom status: dialog builds a trimmed custom emoji status clearing after one hour");
    check(self_custom_status_build(utf8_literal("\xF0\x9F\x98\x80"), utf8_literal("x"), SelfCustomStatusClear::today,
                                   10'000'000, 86'000'000, &built) &&
              built.expires_at_ms == 10'400'000 && built.emoji_name_bytes == 4 && !built.emoji_id,
          "custom status: Today clears at the next local midnight");
    check(self_custom_status_build({}, utf8_literal("x"), SelfCustomStatusClear::never, 1, 0, &built) &&
              !built.expires_at_ms && self_custom_status_build({}, utf8_literal("  "), SelfCustomStatusClear::hours_4,
                                                                1, 0, &built) &&
              !built.present,
          "custom status: Don't clear has no expiry and an empty dialog clears");
    char long_text[kSelfCustomStatusTextCodepoints + 1];
    for (auto& c : long_text) c = 'a';
    check(!self_custom_status_build(utf8_literal("<:x:abc>"), {}, SelfCustomStatusClear::never, 1, 0, &built) &&
              !self_custom_status_build({}, {long_text, sizeof(long_text)}, SelfCustomStatusClear::never, 1, 0, &built) &&
              self_custom_status_build({}, {long_text, sizeof(long_text) - 1}, SelfCustomStatusClear::never, 1, 0, &built),
          "custom status: malformed custom emoji and text past 128 characters are rejected");
}

void presence_activity(Check check) noexcept {
    u8 output[512]{};
    const GatewayCustomStatusActivity custom{utf8_literal("Busy \"now\""), utf8_literal("smile"), 42, 9000};
    const auto written = gateway_write_presence_update({0, GatewayUserStatus::dnd, false, false}, &custom, nullptr,
                                                       {output, sizeof(output)});
    constexpr auto expected = utf8_literal(
        "{\"op\":3,\"d\":{\"status\":\"dnd\",\"since\":0,\"activities\":[{\"name\":\"Custom Status\",\"type\":4,"
        "\"state\":\"Busy \\\"now\\\"\",\"timestamps\":{\"end\":9000},\"emoji\":{\"id\":\"42\",\"name\":\"smile\","
        "\"animated\":false}}],\"afk\":false}}");
    check(written.ok() && equals(reinterpret_cast<const char*>(output), written.bytes, expected),
          "presence: custom status publishes as a type 4 activity");
    const auto plain = gateway_write_presence_update({0, GatewayUserStatus::online, false, false}, nullptr, nullptr,
                                                     {output, sizeof(output)});
    check(plain.ok() && equals(reinterpret_cast<const char*>(output), plain.bytes,
                               utf8_literal("{\"op\":3,\"d\":{\"status\":\"online\",\"since\":0,\"activities\":[],"
                                            "\"afk\":false}}")),
          "presence: without a custom status the activity set stays empty");
    check(!gateway_write_presence_update({0, GatewayUserStatus::dnd, false, false}, &custom, nullptr, {output, 120})
               .ok(),
          "presence: truncated output is rejected");
}

void mentions(Check check) noexcept {
    u8 target[kMentionsMaximumTargetBytes]{};
    const u32 first = write_mentions_target({0, 0, kMentionsPageLimit, true, true}, {target, sizeof(target)});
    check(equals(reinterpret_cast<const char*>(target), first,
                 utf8_literal("/api/v9/users/@me/mentions?limit=25&roles=true&everyone=true")),
          "mentions: first page queries every server with roles and @everyone");
    const u32 next = write_mentions_target({300, 10, kMentionsPageLimit, false, true}, {target, sizeof(target)});
    check(equals(reinterpret_cast<const char*>(target), next,
                 utf8_literal("/api/v9/users/@me/mentions?limit=25&roles=false&everyone=true&guild_id=10&before=300")),
          "mentions: later pages filter the server and continue before the oldest mention");
    check(!write_mentions_target({0, 0, 0, true, true}, {target, sizeof(target)}), "mentions: zero limit rejected");
    static u32 page[2048];
    static char text[4096];
    static GatewayMessageEvent events[4];
    constexpr auto body = utf8_literal(
        R"([{"id":"500","channel_id":"7","author":{"id":"41","username":"ana"},"content":"<@1> hi","timestamp":"2026-10-06T12:00:00Z"},)"
        R"({"id":"400","channel_id":"8","author":{"id":"42","username":"bo"},"content":"@everyone","timestamp":"2026-10-06T11:00:00Z","mention_everyone":true}])");
    const auto decoded = decode_message_mentions_page(body, {page, 2048}, 32, {text, sizeof(text)},
                                                      {events, 4}, {});
    check(decoded.ok() && decoded.page.count == 2 && events[0].channel_id == 7 && events[1].channel_id == 8 &&
              events[1].id == 400 && !mentions_has_more(decoded.page.count, kMentionsPageLimit),
          "mentions: a page spans channels and a short page ends paging");
    const auto empty = decode_message_mentions_page(utf8_literal("[]"), {page, 2048}, 32,
                                                    {text, sizeof(text)}, {events, 4}, {});
    check(empty.ok() && !empty.page.count, "mentions: an empty page decodes");
    check(!decode_message_mentions_page(utf8_literal("{\"message\":\"x\"}"), {page, 2048}, 32,
                                        {text, sizeof(text)}, {events, 4}, {})
               .ok(),
          "mentions: an error object is not a page");
    check(mentions_has_more(25, 25), "mentions: a full page may continue");
    constexpr auto avatar_body = utf8_literal(
        R"([{"id":"501","channel_id":"7","author":{"id":"43","username":"cy","avatar":"a_0123456789abcdef0123456789abcdef"},"content":"<@1>","timestamp":"2026-10-06T12:00:00Z"},)"
        R"({"id":"502","channel_id":"7","author":{"id":"44","username":"di","avatar":null},"content":"<@1>","timestamp":"2026-10-06T11:00:00Z"}])");
    const auto avatars = decode_message_mentions_page(avatar_body, {page, 2048}, 32,
                                                      {text, sizeof(text)}, {events, 4}, {});
    check(avatars.ok() && avatars.page.count == 2 && events[0].author_id == 43 &&
              utf8_equal(events[0].author_avatar_hash, utf8_literal("a_0123456789abcdef0123456789abcdef")) &&
              events[1].author_id == 44 && !events[1].author_avatar_hash.bytes,
          "mentions: author ids and avatar hashes decode for inbox card avatars");
}
} // namespace

void test_notification_controls(Check check) noexcept {
    guild_settings_bodies(check);
    mute_queries(check);
    custom_status_codec(check);
    presence_activity(check);
    mentions(check);
}

namespace {
NotificationSettingsDecodeError decode(Utf8View text,Slice<MessageNotificationGuildSetting>g,
    Slice<MessageNotificationOverride>o,NotificationSettingsPacket*p) noexcept {
    u32 scratch[512]{};const auto scan=json_scan_structurals_avx1(text,{scratch,512});
    if(!scan.ok())return NotificationSettingsDecodeError::json;
    const JsonIndexedDocument doc{text,{scratch,scan.count}};
    return decode_notification_settings(doc,{text,0,JsonValueKind::object},g,o,p);
}
// The decoder reads base64 settings; encode raw protobuf fixtures first.
NotificationSettingsDecodeError decode_global(ConstSlice<u8> bytes,MessageNotificationGlobal*out) noexcept {
    char encoded[64]{};const auto base=base64_encode(bytes,{encoded,64});
    return base.ok()?decode_notification_global_base64({encoded,base.bytes},out):NotificationSettingsDecodeError::input;
}
}
void test_notification_settings_wire(void(*check)(bool,const char*)noexcept) noexcept {
    using E=NotificationSettingsDecodeError;MessageNotificationGuildSetting g[3]{};MessageNotificationOverride o[4]{};NotificationSettingsPacket packet{};
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"muted\":true,\"mute_config\":{\"end_time\":\"1970-01-01T00:00:01.000Z\"},\"channel_overrides\":[{\"channel_id\":\"20\",\"message_notifications\":1,\"mute_config\":null}]}"),{g,3},{o,4},&packet)==E::none&&packet.override_count==1&&
          g[0].setting.mute_end_ms==1000&&(o[0].setting.fields&notification_mute_end)&&o[0].setting.mute_end_ms==0,"mute timestamp and explicit null clear");
    packet.override_count=99;
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"muted\":true,\"muted\":false}"),{g,3},{o,4},&packet)==E::duplicate&&packet.override_count==99,"duplicate field rejects without publishing header");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"channel_overrides\":[{\"channel_id\":\"20\",\"muted\":true},{\"channel_id\":\"20\",\"muted\":false}]}"),{g,3},{o,4},&packet)==E::none&&
          packet.override_count==1&&packet.dropped==1&&o[0].setting.muted,"a repeated override channel drops the repeat alone");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"message_notifications\":4}"),{g,3},{o,4},&packet)==E::none&&
          !(g[0].setting.fields&notification_level)&&packet.ignored==1,"an invalid setting enum is ignored alone");
    // Userdoccers (resources/user-settings#user-guild-settings-object): nulls where values are expected, wrong value
    // types, a numeric snowflake (its example's "guild_id": 373), unknown fields and malformed overrides drop only
    // themselves; the entry and its other overrides stay.
    check(decode(utf8_literal("{\"guild_id\":10,\"muted\":null,\"flags\":null,\"version\":null,\"suppress_everyone\":1,"
                              "\"notify_highlights\":0,\"mute_scheduled_events\":false,\"message_notifications\":7,"
                              "\"mute_config\":{\"end_time\":null,\"selected_time_window\":-1},\"channel_overrides\":["
                              "{\"channel_id\":\"20\",\"muted\":true,\"mute_config\":null,\"collapsed\":true,\"flags\":4096},"
                              "{\"muted\":true},{\"channel_id\":\"\",\"muted\":true},7,"
                              "{\"channel_id\":21,\"muted\":true,\"mute_config\":{\"end_time\":\"soon\"}}]}"),{g,3},{o,4},&packet)==E::none&&
          g[0].guild_id==10&&!(g[0].setting.fields&(notification_muted|notification_flags|notification_level|
                                                    notification_suppress_everyone))&&
          (g[0].setting.fields&notification_mute_end)&&!packet.version_known&&packet.override_count==2&&
          o[0].channel_id==20&&o[0].setting.muted&&o[0].setting.flags==4096&&o[1].channel_id==21&&o[1].setting.muted&&
          !(o[1].setting.fields&notification_mute_end)&&packet.dropped==3&&packet.ignored==3,
          "tolerant entry: nulls, wrong types and malformed overrides drop alone");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"channel_overrides\":[{\"channel_id\":\"20\"}]}"),{g,3},{nullptr,0},&packet)==E::capacity,"bounded override staging capacity");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"message_notifications\":null,\"mute_config\":{}}"),{g,3},{o,4},&packet)==E::none&&g[0].setting.level==MessageNotificationLevel::inherit&&!(g[0].setting.fields&notification_mute_end),"null setting inherits and absent mute end preserves");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"version\":17}"),{g,3},{o,4},&packet)==E::none&&packet.version_known&&packet.version==17,"full entry carries its update version");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"hide_muted_channels\":true,\"flags\":16384,\"channel_overrides\":[{\"channel_id\":\"20\",\"flags\":4096}]}"),{g,3},{o,4},&packet)==E::none&&
          (g[0].setting.fields&notification_hide_muted)&&g[0].setting.hide_muted_channels&&g[0].setting.flags==16384&&
          (o[0].setting.fields&notification_flags)&&o[0].setting.flags==4096,
          "USER_GUILD_SETTINGS_UPDATE carries hide_muted_channels, guild opt-in flags and channel opt-in flags");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"hide_muted_channels\":true,\"hide_muted_channels\":false}"),{g,3},{o,4},&packet)==E::duplicate,
          "duplicate hide_muted_channels rejected");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"notify_highlights\":1,\"mute_scheduled_events\":true,\"mobile_push\":false}"),{g,3},{o,4},&packet)==E::none&&
          (g[0].setting.fields&notification_highlights)&&g[0].setting.notify_highlights==1&&
          (g[0].setting.fields&notification_mute_events)&&g[0].setting.mute_scheduled_events&&
          (g[0].setting.fields&notification_mobile_push)&&!g[0].setting.mobile_push&&!packet.ignored,
          "an entry carries its highlight level, new events mute and mobile push");
    check(decode(utf8_literal("{\"guild_id\":\"10\",\"notify_highlights\":3}"),{g,3},{o,4},&packet)==E::none&&
          !(g[0].setting.fields&notification_highlights)&&packet.ignored==1,
          "an unknown highlight level is ignored alone");
    // root notifications(7): quiet wrapper(5)->bool; expiry(6) fixed64.
    // root status(11): status wrapper(1)->StringValue dnd.
    const u8 bytes[]={0x3a,13,0x2a,2,8,1,0x31,0xe8,3,0,0,0,0,0,0,0x5a,7,0x0a,5,0x0a,3,'d','n','d'};
    MessageNotificationGlobal global{};check(decode_global({bytes,sizeof(bytes)},&global)==E::none&&global.quiet&&global.focus_expires_ms==1000&&global.status==MessageNotificationStatus::dnd,"minimal nested protobuf subset");
    const u8 empty_wrapper[]={0x3a,2,0x2a,0};check(decode_global({empty_wrapper,4},&global)==E::none&&(global.fields&notification_quiet)&&!global.quiet,"empty present wrapper carries protobuf default false");
    const u8 empty_notifications[]={0x3a,0};
    check(decode_global({empty_notifications,2},&global)==E::none&&global.fields==(notification_quiet|notification_focus_expiry)&&!global.quiet&&!global.focus_expires_ms&&
          global.reactions==MessageNotificationReactions::all,
        "present empty notifications group projects both replacement defaults");
    // notifications(7): reaction_notifications(7) varint ONLY_DMS.
    const u8 reactions_direct[]={0x3a,2,0x38,1};MessageNotificationGlobal direct{};
    check(decode_global({reactions_direct,4},&direct)==E::none&&direct.reactions==MessageNotificationReactions::direct_only,
        "reaction notifications setting decodes from the notifications group");
    MessageNotificationGlobal retained{100,200,15,true,MessageNotificationStatus::dnd};
    message_notifications_apply_global(&retained,global,true);
    check(!retained.quiet&&!retained.focus_expires_ms&&retained.status==MessageNotificationStatus::dnd&&retained.status_expires_ms==200,
        "partial notifications group resets its members and preserves omitted status group");
    const u8 empty_status[]={0x5a,0};
    check(decode_global({empty_status,2},&global)==E::none&&global.fields==(notification_status|notification_status_expiry)&&global.status==MessageNotificationStatus::unknown&&!global.status_expires_ms,
        "present empty status group projects unknown status and zero expiry defaults");
    retained={100,200,15,true,MessageNotificationStatus::dnd};message_notifications_apply_global(&retained,global,true);
    check(retained.quiet&&retained.focus_expires_ms==100&&retained.status==MessageNotificationStatus::unknown&&!retained.status_expires_ms,
        "partial status group replaces its members and preserves omitted notifications group");
    const u8 status_only[]={0x5a,7,0x0a,5,0x0a,3,'d','n','d'};
    check(decode_global({status_only,sizeof(status_only)},&global)==E::none&&global.fields==(notification_status|notification_status_expiry)&&global.status==MessageNotificationStatus::dnd&&!global.status_expires_ms,
        "status group with omitted fixed64 expiry explicitly clears prior finite expiry");
    retained={100,200,15,true,MessageNotificationStatus::dnd};
    check(decode_global({},&global)==E::none&&!global.fields,"entire empty partial proto has no present groups");
    message_notifications_apply_global(&retained,global,true);
    check(retained.quiet&&retained.focus_expires_ms==100&&retained.status==MessageNotificationStatus::dnd&&retained.status_expires_ms==200,
        "entire empty partial proto preserves both existing groups");
    const u8 repeated_wrapper[]={0x3a,6,0x2a,2,8,1,0x2a,0};check(decode_global({repeated_wrapper,8},&global)==E::none&&global.quiet,"repeated protobuf message wrapper merges rather than clearing");
    const u8 unknown[]={0x80,1,7,0x3a,4,0x2a,2,8,1};check(decode_global({unknown,sizeof(unknown)},&global)==E::none&&global.quiet,"unknown varint field skipped");
    const u8 malformed[]={0x3a,10,0x2a,2,8,1};global.quiet=false;global.fields=99;
    check(decode_global({malformed,sizeof(malformed)},&global)==E::protobuf&&global.fields==99,"truncated proto leaves output unchanged");
    const u8 overflow[]={0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,2};check(decode_global({overflow,10},&global)==E::protobuf,"overflow varint rejected");
    check(decode_notification_global_base64(utf8_literal("AB=="),&global)==E::base64,"noncanonical base64 rejected before parsing");
}
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_notifications_tests_entry) {
    maicord::test_notification_settings_wire(maicord::check);
    maicord::test_notification_controls(maicord::check);
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
