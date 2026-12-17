#include "../../support/test_check.hpp"
#include "maicord/app/gateway/client.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/core/time.hpp"
#include "../../../src/app/notifications/notifications.hpp"
#include "../../../src/app/account/application_account_switch.hpp"
#include "../../../src/app/shell/state.hpp"
#include "../../../src/app/shell/window_state.hpp"
#include "../../../src/app/gateway/ready_projection.hpp"
#include "../../../src/app/media/media.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "../../../src/app/account/account_ui_runtime.hpp"
#include "../../support/gateway_message_scratch.hpp"
#include "voice/voice.hpp"
#include "maicord/app/voice/connection_sound.hpp"
#include "maicord/platform/audio/notification_audio.hpp"
#include "maicord/platform/desktop/notification_identity.hpp"
#include "../../support/test_user_bank.hpp"
#include "maicord/app/plugins/pipeline.hpp"

namespace maicord {
namespace notification_application_probe {
using namespace app_detail;
u32 taskbar_flashes;
char spoken[2048];
u32 spoken_bytes, speech_count;
bool tts_command = true, deafened;
struct Captured {
    DesktopNotificationActivation target;
    char title[256], body[1024], conversation[256];
    u32 title_bytes, body_bytes, conversation_bytes;
    DesktopNotificationKind kind;
    bool silent;
};
struct Answered {
    u64 channel_id;
    char text[64];
    u32 text_bytes, sends, reads;
};
Answered answered;
// What the fake in-app notification (src/app/android/in_app_notice.hpp) took.
struct InApp {
    DesktopNotificationActivation target;
    char title[64], conversation[64];
    u32 title_bytes, conversation_bytes, count;
    u64 author_id;
};
InApp in_app{};
// What the fake audio worker keeps of a request. NotificationAudioRequest has a nonzero member default (its clip's
// sample rate), which would make the whole fixture initialized data in the image.
struct Sound {
    u64 epoch;
    u32 clip_id;
    float gain;
};
struct Fixture {
    AccountUiRuntime ui;
    GuildRecord guilds[4];
    ChannelRecord channels[32];
    RoleRecord roles[16];
    PermissionOverwriteRecord overwrites[32];
    u16 guild_order[4], channel_order[32];
    u8 names[8192];
    TestUserBank<16, 4096> users_bank;
    MessageStore messages;
    MessageRecord message_rows[8];
    u32 message_order[8], heights[8];
    u64 fenwick[8], bulk_ids[kGatewayBulkDeleteMaximumIds], guild_ids[4];
    u8 message_text[4096], pump_scratch[kMessageEventPumpPayloadCapacity];
    UiVariableList list;
    MessageTimeline timeline;
    u32 arrays[4096], records[4096];
    alignas(8) char payload[32 * 1024], header[4096], source[8192];
    Captured last;
    Sound sounds[64];
    NotificationAudioStatus sound_status;
    NotificationAudioResult sound_result;
    NotificationAudioGain audio_gain;
    void* audio_context;
    u64 sound_now, audio_epoch;
    u32 sound_count;
    bool audio_enabled;
    GatewayClientEvent completion;
    MessageEventPumpConsumeResult consumed;
    u32 delivered, relationship_flags, navigation_calls;
    DesktopNotificationActivation removals[64];
    DesktopNotificationResult removal_result;
    DesktopNotificationShowState show_state;
    u64 channel_removed;
    u32 removal_count, channel_removals, show_action;
    bool relationship_known, hold_completion, sink_valid, auto_drain, enroll;
    // The owner does not see the events: an account image's stores come without a READY of their own.
    bool detached;
    DesktopNotificationActivation activations[4];
    u32 activation_count, profile_removals;
    u64 navigated_channel, navigated_message;
    app_detail::AccountSwitchEntry switch_entry;
    u64 switch_users[8];
    u32 switch_calls;
    bool switch_busy;
    ReadStateEntry read_pending[32];
    PrivateChannelRecord private_records[8];
    u64 private_recipients[32];
};
Fixture fixture{};

void capture(const DesktopNotificationPayload& payload) noexcept {
    auto& f = fixture;
    ++f.delivered;
    f.last = {};
    f.last.target = payload.target;
    f.last.silent = payload.silent;
    if (payload.title.bytes > sizeof(f.last.title) || payload.body.bytes > sizeof(f.last.body) ||
        (payload.title.bytes && !payload.title.data) || (payload.body.bytes && !payload.body.data)) {
        f.sink_valid = false; return;
    }
    f.last.title_bytes = payload.title.bytes;
    f.last.body_bytes = payload.body.bytes;
    copy_bytes(f.last.title, payload.title.data, payload.title.bytes);
    copy_bytes(f.last.body, payload.body.data, payload.body.bytes);
    f.last.kind = payload.kind;
    f.last.conversation_bytes = utf8_copy_truncated(f.last.conversation, payload.conversation);
    const u32 action=f.show_action; f.show_action=0;
    if(action==1) application_notifications_ack(&g_app,payload.target.channel_id);
    else if(action==2) application_notifications_account_stop(&g_app);
    else if(action==3 || action==5) {
        if(action==5) g_app.account.status.profile_id=88;
        GatewayClientEvent ready_event{}; ready_event.kind=GatewayClientEventKind::ready;
        application_notifications_gateway(&g_app,ready_event,{});
    }
    else if(action==4) g_app.account.status.profile_id=88;
}
void focus(bool foreground) noexcept {
    g_window_state.visible=true; g_window_state.minimized=false;
    application_window_observe_activation(foreground,0);
}

bool publish(void*, const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    auto& f = fixture;
    if (f.hold_completion && event.dispatch_kind == GatewayClientDispatchKind::ready_state_complete) {
        f.completion = event;
        return true;
    }
    if (!f.detached) application_notifications_gateway(&g_app, event, payload);
    f.consumed = message_event_pump_consume(&g_app.message_pump, event, payload);
    if(f.auto_drain && event.kind==GatewayClientEventKind::dispatch &&
        event.dispatch_kind==GatewayClientDispatchKind::message_create) application_notifications_drain(&g_app);
    return f.consumed.ok();
}
bool initialize(bool enrolled = true) noexcept {
    application_notifications_release(&g_app);
    clear_bytes(&g_app, sizeof(g_app));
    focus(false);
    auto& f = fixture;
    f.delivered = f.relationship_flags = f.navigation_calls = 0;
    f.relationship_known = f.sink_valid = true; f.hold_completion = false;
    f.auto_drain = true; f.enroll = enrolled; f.detached = false;
    f.sound_count=0; f.sound_now=0; f.sound_status={};
    f.sound_status.enabled=true; f.sound_result={};
    f.last = {}; f.completion = {}; f.consumed = {};
    f.removal_count=f.channel_removals=f.show_action=0; f.channel_removed=0; f.removal_result={};
    f.show_state=DesktopNotificationShowState::submitted;
    clear_bytes(f.removals,sizeof(f.removals));
    g_app.preferences = client_preferences_defaults();
    g_app.account.status.profile_id = 77;
    g_app.account_ui = &f.ui;
    if (!chat_state_store_initialize(&f.ui.chat_state, {f.guilds, 4}, {f.guild_order, 4},
            {f.channels, 32}, {f.channel_order, 32}, {f.names, sizeof(f.names)}) ||
        !chat_state_store_bind_permissions(&f.ui.chat_state, {f.roles, 16}, {f.overwrites, 32}) ||
        !read_state_initialize(&f.ui.read_state_store, {f.read_pending, 32}) ||
        !read_state_bind(&f.ui.chat_state, &f.ui.read_state_store) ||
        !private_channel_store_initialize(&f.ui.private_channel_store, {f.private_records, 8},
            {f.private_recipients, 32}) ||
        !f.users_bank.init(&f.ui.user_store) ||
        !(f.ui.chat_state.private_channels = &f.ui.private_channel_store) ||
        !message_store_initialize(&f.messages, {f.message_rows, 8}, {f.message_order, 8},
            {f.message_text, sizeof(f.message_text)}) ||
        !ui_variable_list_initialize(&f.list, {f.heights, 8}, {f.fenwick, 8}, 0, 100) ||
        !message_timeline_initialize(&f.timeline, &f.messages, &f.list, 100, 200, true) ||
        !message_event_pump_initialize(&g_app.message_pump, &f.timeline,
            {f.pump_scratch, sizeof(f.pump_scratch)}, {f.bulk_ids, kGatewayBulkDeleteMaximumIds},
            MessageContentAvailability::available) ||
        !message_event_pump_set_state_store(&g_app.message_pump, &f.ui.chat_state, {f.guild_ids, 4})) return false;
    g_app.message_pump.users = &f.ui.user_store;
    g_app.message_pump.message_create_observe = application_notifications_message;
    g_app.message_pump.message_create_context = &g_app;
    g_app.message_pump.read_badge = application_notifications_read_badge;
    g_app.message_pump.read_badge_context = &g_app;
    return application_notifications_initialize(&g_app);
}
// Synthetic public IDs only. READY and all mutations go through the production
// typed producers; no pre-decoded policy records are planted in the owner.
// Discord sends hide_muted_channels on every guild entry, so READY carries it.
constexpr auto ready = utf8_literal(R"({"v":9,"user":{"id":"1","username":"self"},"session_id":"notification-fixture","resume_gateway_url":"wss://gateway.discord.gg","users":[{"id":"2","username":"Peer"}],"guilds":[{"id":"10","name":"Guild","owner_id":"99","default_message_notifications":0,"joined_at":"2026-10-01T00:00:00Z","roles":[{"id":"10","name":"@everyone","permissions":"68608"}],"members":[{"user":{"id":"1","username":"self"},"roles":[]}],"channels":[{"id":"20","type":0,"name":"selected","permission_overwrites":[]},{"id":"21","type":0,"name":"other","permission_overwrites":[]},{"id":"22","type":4,"name":"category","permission_overwrites":[]}],"threads":[]}],"user_guild_settings":{"entries":[{"guild_id":"10","message_notifications":0,"muted":false,"hide_muted_channels":false,"channel_overrides":[{"channel_id":"21","message_notifications":3}]}],"partial":false,"version":10},"notification_settings":{"flags":0},"user_settings_proto":""})");
bool decode_ready(Utf8View input, GatewayReady* decoded) noexcept {
    const auto scan = json_scan_structurals_avx1(input, {fixture.arrays, 4096});
    return scan.ok() && gateway_decode_ready({input, {fixture.arrays, scan.count}}, {input, 0, JsonValueKind::object}, 64,
                                             decoded).ok();
}
bool hydrate(Utf8View input = ready, u64 sequence = 10, bool hold = false,
    Utf8View settings_override = {}) noexcept {
    auto& f = fixture;
    f.hold_completion = hold;
    GatewayReady decoded{};
    if (!decode_ready(input, &decoded)) return false;
    if(settings_override.data) decoded.user_guild_settings={settings_override,0,JsonValueKind::object};
    const auto result = gateway_ready_project(decoded,
        {{f.arrays, 4096}, {f.records, 4096}, {f.payload, sizeof(f.payload)}, {f.header, sizeof(f.header)}},
        sequence, 1000, publish, nullptr, nullptr);
    f.hold_completion = false;
    const bool valid = result.ok() && chat_state_store_select_channel(&f.ui.chat_state, 20).ok();
    return valid;
}
bool dispatch(Utf8View name, Utf8View json, u64 sequence = 20) noexcept {
    auto& f = fixture;
    GatewayEnvelope envelope{};
    envelope.opcode = 0; envelope.has_event_name = envelope.has_sequence = true;
    envelope.event_name = {name, 0, false}; envelope.data = {json, 0, JsonValueKind::object};
    envelope.sequence = sequence;
    GatewayClientEvent event{}; ConstSlice<u8> payload{};
    if (!gateway_client_route_dispatch(envelope, {f.records, 4096}, 64,
            {f.payload, sizeof(f.payload)}, {f.bulk_ids, kGatewayBulkDeleteMaximumIds}, 1, &event, &payload, gateway_test_message_scratch()).ok()) return false;
    return publish(nullptr, event, payload);
}
bool lifecycle(GatewayClientEventKind kind) noexcept {
    GatewayClientEvent event{}; event.kind = kind;
    return publish(nullptr, event, {});
}
bool message(u64 id, u64 sequence, u64 channel = 21,
    Utf8View content = utf8_literal("\"hello\""), u64 author = 2,
    Utf8View extra = {}, Utf8View author_name = utf8_literal("Peer"), u32 author_flags = 0,u16 message_type=0) noexcept {
    auto& f = fixture;
    ProtocolWriter writer{{reinterpret_cast<u8*>(f.source), sizeof(f.source)}, 0};
    const auto append = [&](Utf8View text) noexcept {
        return protocol_writer_append_bytes(&writer, reinterpret_cast<const u8*>(text.data), text.bytes);
    };
    if (!protocol_writer_append_literal(&writer, "{\"id\":\"") || !protocol_writer_append_u64(&writer, id) ||
        !protocol_writer_append_literal(&writer, "\",\"channel_id\":\"") || !protocol_writer_append_u64(&writer, channel) ||
        !protocol_writer_append_literal(&writer, "\",\"type\":") || !protocol_writer_append_u64(&writer,message_type) ||
        !protocol_writer_append_literal(&writer, ",\"author\":{\"id\":\"") ||
        !protocol_writer_append_u64(&writer, author) ||
        !protocol_writer_append_literal(&writer, "\",\"username\":\"") || !append(author_name) ||
        !protocol_writer_append_literal(&writer, "\",\"public_flags\":") ||
        !protocol_writer_append_u64(&writer, author_flags) ||
        !protocol_writer_append_literal(&writer, "},\"content\":") || !append(content) ||
        !protocol_writer_append_literal(&writer, ",\"timestamp\":\"2026-10-02T00:00:00Z\",\"mention_everyone\":false,\"mentions\":[],\"mention_roles\":[]") ||
        !append(extra) || !protocol_writer_append_byte(&writer, '}')) return false;
    return dispatch(utf8_literal("MESSAGE_CREATE"), {f.source, writer.used}, sequence);
}
bool body(Utf8View expected) noexcept {
    return utf8_equal({fixture.last.body, fixture.last.body_bytes}, expected);
}
bool safe_text() noexcept {
    const auto& row = fixture.last;
    for (u32 i = 0; i < row.title_bytes; ++i) if (!row.title[i]) return false;
    for (u32 i = 0; i < row.body_bytes; ++i) if (!row.body[i]) return false;
    return fixture.sink_valid;
}
bool settings(Utf8View json) noexcept { return dispatch(utf8_literal("USER_GUILD_SETTINGS_UPDATE"), json); }
bool global(Utf8View json) noexcept { return dispatch(utf8_literal("USER_SETTINGS_PROTO_UPDATE"), json); }
const MessageNotificationStore& settings_store() noexcept { return *application_notifications_store(&g_app); }
}

constexpr auto dm_ready = utf8_literal(R"({"v":9,"user":{"id":"1","username":"self"},"session_id":"notification-fixture","resume_gateway_url":"wss://gateway.discord.gg","users":[{"id":"2","username":"Peer"},{"id":"3","username":"Other"}],"guilds":[{"id":"10","name":"Guild","owner_id":"99","default_message_notifications":0,"joined_at":"2026-10-01T00:00:00Z","roles":[{"id":"10","name":"@everyone","permissions":"68608"}],"members":[{"user":{"id":"1","username":"self"},"roles":[]}],"channels":[{"id":"20","type":0,"name":"selected","permission_overwrites":[]},{"id":"21","type":0,"name":"other","permission_overwrites":[]}],"threads":[]}],"private_channels":[{"id":"40","type":1,"recipient_ids":["2"],"last_message_id":"40"},{"id":"41","type":3,"recipient_ids":["2","3"],"owner_id":"2","name":"Group","last_message_id":"41"},{"id":"42","type":1,"recipient_ids":["3"],"last_message_id":"42"},{"id":"43","type":1,"recipient_ids":["3"],"last_message_id":"4300"}],"read_state":{"entries":[{"id":"43","last_message_id":"4200","mention_count":2}],"partial":false,"version":1},"user_guild_settings":{"entries":[{"guild_id":"10","message_notifications":1,"muted":false,"channel_overrides":[]},{"guild_id":null,"message_notifications":3,"muted":false,"channel_overrides":[{"channel_id":"42","muted":true,"message_notifications":3}]}],"partial":false,"version":10},"notification_settings":{"flags":0},"user_settings_proto":""})");
// Android: each notification names its conversation and its channel kind, and a notification's Reply and Mark as Read
// go through the plugin host's send and mark read and withdraw the conversation's notification.
void android_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f=fixture;
    const auto conversation=[&](Utf8View expected) noexcept {
        return utf8_equal({f.last.conversation,f.last.conversation_bytes},expected);
    };
    check(initialize() && hydrate(),"android notifications: the owner hydrates");
    check(message(1300,2) && f.delivered==1 && f.last.kind==DesktopNotificationKind::message &&
        conversation(utf8_literal("Guild #other")),
        "android notifications: a server message names \"Server #channel\" and goes to the server messages");
    check(dispatch(utf8_literal("MESSAGE_CREATE"),utf8_literal(R"({"id":"1301","channel_id":"21","type":0,"author":{"id":"2","username":"Peer","public_flags":0},"content":"hi","timestamp":"2026-10-02T00:00:00Z","mention_everyone":false,"mentions":[{"id":"1","username":"self"}],"mention_roles":[]})"),3) &&
        f.delivered==2 && f.last.kind==DesktopNotificationKind::mention && conversation(utf8_literal("Guild #other")),
        "android notifications: a message that pings the user goes to the mentions");
    answered={};
    const u32 withdrawn=f.channel_removals;
    check(application_notifications_answer(&g_app,{77,21,1301},true,utf8_literal("on my way")) &&
        answered.sends==1 && answered.channel_id==21 &&
        utf8_equal({answered.text,answered.text_bytes},utf8_literal("on my way")) &&
        f.channel_removals==withdrawn+1 && f.channel_removed==21,
        "android notifications: Reply sends its text to the conversation and withdraws its notification");
    check(application_notifications_answer(&g_app,{77,21,1301},false,{}) && answered.reads==1 &&
        answered.sends==1 && f.channel_removals==withdrawn+2,
        "android notifications: Mark as Read reads the conversation and withdraws its notification");
    check(!application_notifications_answer(&g_app,{88,21,1301},true,utf8_literal("lost")) && answered.sends==1 &&
        answered.reads==1 && f.channel_removals==withdrawn+2,
        "android notifications: a notification of another account answers nothing");
    check(initialize() && hydrate(dm_ready) && message(4001,11,40) && f.last.kind==DesktopNotificationKind::direct &&
        !f.last.conversation_bytes,
        "android notifications: a direct message has no conversation name and goes to the direct messages");
    check(message(4101,12,41) && f.last.kind==DesktopNotificationKind::direct,
        "android notifications: a group conversation goes to the direct messages");
    application_notifications_release(&g_app);
    // In front on another conversation the message is Discord's in-app card, not the system's notification.
    check(initialize() && hydrate(),"android in-app: the owner hydrates");
    focus(true);
    in_app={};
    const u32 shown=f.delivered;
    check(message(1310,2) && f.delivered==shown && in_app.count==1 && in_app.target.channel_id==21 &&
        in_app.target.message_id==1310 && in_app.target.profile_id==77 && in_app.author_id==2 &&
        utf8_equal({in_app.title,in_app.title_bytes},utf8_literal("Peer")) &&
        utf8_equal({in_app.conversation,in_app.conversation_bytes},utf8_literal("Guild #other")),
        "android in-app: in front on another conversation the card shows with the author and the conversation");
    check(message(1311,3,20) && f.delivered==shown && in_app.count==1,
        "android in-app: the open conversation shows neither");
    focus(false);
    check(message(1312,4) && f.delivered==shown+1 && in_app.count==1,
        "android in-app: in the background the system's notification shows");
    application_notifications_release(&g_app);
}

// Issue #42: each server counts its own settings version, so a USER_GUILD_SETTINGS_UPDATE of one server carries a
// version below another server's. The official client applies every update; the owner did not apply one older than
// the highest version READY held, so a mute made in another client while MaiCord ran never showed.
void live_settings_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    constexpr auto versions = utf8_literal(
        R"({"entries":[{"guild_id":"10","message_notifications":0,"muted":false,"version":50,"channel_overrides":[]},)"
        R"({"guild_id":"11","message_notifications":0,"muted":false,"version":900,"channel_overrides":[]}],)"
        R"("partial":false,"version":900})");
    check(initialize() && hydrate(ready,10,false,versions) &&
              !message_notifications_override_muted(settings_store(),10,21,1000) &&
              settings(utf8_literal(R"({"guild_id":"10","message_notifications":0,"muted":false,"version":51,)"
                                    R"("channel_overrides":[{"channel_id":"21","muted":true,"mute_config":null}]})")) &&
              message_notifications_override_muted(settings_store(),10,21,1000),
          "live settings: a server's update below another server's version applies its channel mute");
    application_notifications_release(&g_app);
}

// Issue #42: READY's user_guild_settings also holds the entries of every server the account left, which can be more
// than the store holds (one row for each server the account can be in, and one for its private channels). The owner
// applied them in READY's order, so a server listed after the store filled lost its channel mutes, and a mute made
// later in that server (MaiCord's own and the server's echo) found no room either. The refused entries also left the
// settings incomplete, so no message notified at all.
void left_server_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    static char text[8192];
    ProtocolWriter writer{{reinterpret_cast<u8*>(text), sizeof(text)}, 0};
    bool written = protocol_writer_append_literal(&writer, R"({"entries":[)");
    for (u64 left = 1000; written && left < 1300; ++left)
        written = protocol_writer_append_literal(&writer, R"({"guild_id":")") &&
                  protocol_writer_append_u64(&writer, left) && protocol_writer_append_literal(&writer, R"("},)");
    written = written && protocol_writer_append_literal(&writer,
        R"({"guild_id":"10","message_notifications":0,"muted":false,)"
        R"("channel_overrides":[{"channel_id":"21","muted":true,"mute_config":null}]}],"partial":false})");
    check(written && initialize() && hydrate(ready,10,false,{text,writer.used}) &&
              message_notifications_override_muted(settings_store(),10,21,1000) &&
              message(800,11,20) && fixture.delivered==1 && message(801,12,21) && fixture.delivered==1,
          "left servers: READY keeps the channel mutes of a server listed after 300 entries of servers the account left");
    MessageNotificationSetting muted{};
    muted.fields = notification_muted; muted.muted = true;
    check(application_notifications_project(&g_app,10,20,muted) &&
              message_notifications_override_muted(settings_store(),10,20,1000) &&
              settings(utf8_literal(R"({"guild_id":"10","message_notifications":0,"muted":false,"channel_overrides":[)"
                                    R"({"channel_id":"20","muted":true,"mute_config":null},)"
                                    R"({"channel_id":"21","muted":false,"mute_config":null}]})")) &&
              message_notifications_override_muted(settings_store(),10,20,1000) &&
              !message_notifications_override_muted(settings_store(),10,21,1000),
          "left servers: a mute made in MaiCord and the server's settings update apply");
    application_notifications_release(&g_app);
}

// A session resumed from the account image (Android's start within 180 s of the image's sequence) brings no READY:
// the image keeps the settings the owner read (application_notifications_image), the start restores them, and that
// session's RESUMED arms the owner with them. A later READY replaces them.
void image_resume_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f=fixture;
    constexpr auto muted = utf8_literal(
        R"({"entries":[{"guild_id":"10","message_notifications":0,"muted":false,"hide_muted_channels":false,)"
        R"("channel_overrides":[{"channel_id":"21","muted":true,"mute_config":null,"message_notifications":3}]}],)"
        R"("partial":false,"version":12})");
    static u8 image[4096];
    u32 bytes=0;
    check(initialize() && hydrate(ready,10,false,muted) && message(700,11,20) && f.delivered==1 &&
        message(701,12,21) && f.delivered==1 && (bytes=application_notifications_image(&g_app,nullptr))!=0 &&
        bytes<=sizeof(image) && application_notifications_image(&g_app,image)==bytes,
        "notification image: the owner writes the settings its READY brought");
    // One server with one channel override: the head, the two rows and the scopes READY gave.
    check(bytes<=512,"notification image: the settings of one server take at most 512 bytes");
    application_notifications_account_stop(&g_app);
    check(application_notifications_image(&g_app,nullptr)==0,"notification image: a stopped owner writes nothing");
    const auto resumed_start=[&]() noexcept {
        if(!initialize()) return false;
        f.detached=true; const bool hydrated=hydrate(); f.detached=false;
        return hydrated;
    };
    check(resumed_start() && message(702,13,20) && f.delivered==0 && lifecycle(GatewayClientEventKind::resumed) &&
        message(703,14,20) && f.delivered==0,
        "notification image: without the image's settings a resumed session posts nothing");
    check(resumed_start() && application_notifications_restore_image(&g_app,77,{image,bytes}) &&
        message(704,15,20) && f.delivered==0,
        "notification image: the restored settings wait for the session's RESUMED");
    check(lifecycle(GatewayClientEventKind::resumed) && message(705,16,20) && f.delivered==1 &&
        f.last.target.profile_id==77 && f.last.target.message_id==705 && message(706,17,21) && f.delivered==1,
        "notification image: RESUMED arms the owner with the image's settings (channel 21 stays muted)");
    check(lifecycle(GatewayClientEventKind::reconnecting) && message(707,18,20) && f.delivered==1 &&
        lifecycle(GatewayClientEventKind::resumed) && message(708,19,20) && f.delivered==2,
        "notification image: a later reconnect of the same session suppresses and resumes as before");
    check(hydrate(ready,30) && message(709,31,21) && f.delivered==3 && f.last.target.message_id==709,
        "notification image: a later READY replaces the image's settings (channel 21 no longer muted)");
    check(resumed_start() && application_notifications_restore_image(&g_app,78,{image,bytes}) &&
        lifecycle(GatewayClientEventKind::resumed) && message(710,40,20) && f.delivered==0,
        "notification image: another account's settings never arm the owner");
    check(resumed_start() && !application_notifications_restore_image(&g_app,77,{image,bytes-1}) &&
        !application_notifications_restore_image(&g_app,77,{image,8}) &&
        lifecycle(GatewayClientEventKind::resumed) && message(711,41,20) && f.delivered==0,
        "notification image: damaged settings restore nothing");
    application_notifications_release(&g_app);
}
void test_application_notifications(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f = fixture;
    const bool owner_initialized=initialize();
    check(owner_initialized,"notification application: owner enrolls over the fake desktop");
    if(!owner_initialized) { application_notifications_release(&g_app); return; }
    const bool initialized = hydrate(ready, 10, true);
    check(initialized, "notification application: owner and actual READY projection hydrate");
    if (!initialized) { application_notifications_release(&g_app); return; }
    check(settings_store().guild_count == 1 && settings_store().override_count == 1,
        "notification application: READY copies the settings");
    check(message(100, 11) && f.delivered == 0,
        "notification application: validated pre-completion create cannot emit");
    check(publish(nullptr, f.completion, {}) && message(500, 12) && f.delivered == 1 && f.last.target.profile_id == 77 &&
        f.last.target.channel_id == 21 && f.last.target.message_id == 500 && body(utf8_literal("hello")) &&
        f.consumed.kind == MessageEventPumpConsumeKind::ignored_dispatch && f.messages.count == 0,
        "notification application: producer completion arms the owner; a real off-selected create emits through observer without selected timeline residency");
    check(message(520, 27, 21, utf8_literal("\"before ||private secret|| after\"")) && f.delivered == 2 &&
        body(utf8_literal("before [Spoiler] after")), "notification application: preview redacts spoiler bytes through production markdown");
    check(message(521, 28, 21, utf8_literal("\"\"")) && f.delivered == 3 && body(utf8_literal("New message")),
        "notification application: empty content has generic preview");
    check(message(522, 29, 21, utf8_literal("\"prefix\\u0000private\"")) && f.delivered == 4 && safe_text() &&
        (f.last.body_bytes == 0 || body(utf8_literal("New message"))),
        "notification application: embedded NUL cannot leak a truncated raw content suffix");
    check(message(523, 30, 21, utf8_literal("\"hello\""), 2, {}, utf8_literal("Peer\\u0000private")) &&
        f.delivered == 5 && safe_text() && f.last.title_bytes == 0,
        "notification application: embedded author NUL cannot become a truncated private title");
    char oversized[780]; oversized[0] = '"';
    for (u32 i = 1; i < sizeof(oversized) - 1; ++i) oversized[i] = 's';
    oversized[sizeof(oversized) - 1] = '"';
    check(message(524, 31, 21, {oversized, sizeof(oversized)}) && f.delivered == 6 && body(utf8_literal("New message")),
        "notification application: oversize preview uses generic label rather than raw source prefix");
    application_notifications_release(&g_app);
    image_resume_regressions(check);
    android_regressions(check);
    live_settings_regressions(check);
    left_server_regressions(check);
}
} // namespace maicord

namespace maicord::app_detail {
// The client's avatar writer needs the renderer: the toasts here carry none.
Utf8View application_notification_avatar_uri(u64, Utf8View, Slice<char>) noexcept { return {}; }
Utf8View application_notification_picture_uri(MediaAssetKey, Slice<char>) noexcept { return {}; }
bool application_friends_show() noexcept { return false; }
void application_taskbar_attention_notify() noexcept { ++notification_application_probe::taskbar_flashes; }
bool application_friends_notification_gates(u64, u32* gates) noexcept {
    if (!gates || !notification_application_probe::fixture.relationship_known) return false;
    *gates = notification_application_probe::fixture.relationship_flags;
    return true;
}
void application_in_app_notice_show(const DesktopNotificationPayload& payload, u64 author_id) noexcept {
    auto& card = notification_application_probe::in_app;
    ++card.count;
    card.target = payload.target;
    card.author_id = author_id;
    card.title_bytes = utf8_copy_truncated(card.title, payload.title);
    card.conversation_bytes = utf8_copy_truncated(card.conversation, payload.conversation);
}
bool application_navigate_known_message(u64 channel, u64 message) noexcept {
    auto& f = notification_application_probe::fixture;
    ++f.navigation_calls;
    f.navigated_channel = channel;
    f.navigated_message = message;
    return false;
}
AccountSwitchEntry application_account_switch_to_user(u64 user_id) noexcept {
    auto& f = notification_application_probe::fixture;
    if (f.switch_calls < 8) f.switch_users[f.switch_calls] = user_id;
    ++f.switch_calls;
    return f.switch_entry;
}
bool application_account_switch_busy() noexcept {
    return notification_application_probe::fixture.switch_busy;
}
bool application_user_settings_tts_command() noexcept {
    return notification_application_probe::tts_command;
}
bool application_user_actions_speak(Utf8View text) noexcept {
    auto& probe = notification_application_probe::spoken;
    notification_application_probe::spoken_bytes = utf8_copy_truncated(probe, text);
    ++notification_application_probe::speech_count;
    return true;
}
UiVoicePanelView application_voice_view() noexcept {
    UiVoicePanelView view{};
    view.self_deaf = notification_application_probe::deafened;
    return view;
}
}

// The calls of src/platform/desktop/notification_identity.cpp and notifications.cpp the owner makes, replaced at link
// time: the identity is present when the test enrolls, each Show reports fixture.show_state, and the fake records the
// closed toast tags and withdrawn channels.
namespace maicord {
using notification_application_probe::fixture;
NotificationIdentityResult notification_identity_set_process(ConstSlice<wchar_t>) noexcept { return {}; }
NotificationIdentityResult notification_identity_check(const NotificationIdentityConfig&) noexcept {
    return fixture.enroll ? NotificationIdentityResult{} : NotificationIdentityResult{NotificationIdentityError::absent};
}
// Never called: the check never reports a stale identity, so the test writes no icon and no registry key.
NotificationIdentityResult notification_identity_create(const NotificationIdentityConfig&) noexcept {
    return {NotificationIdentityError::registry};
}
DesktopNotificationResult desktop_notifications_initialize(DesktopNotifications*, const DesktopNotificationConfig&) noexcept {
    return {};
}
DesktopNotificationShowResult desktop_notifications_show_once(DesktopNotifications*,
                                                              const DesktopNotificationPayload& payload) noexcept {
    const DesktopNotificationShowState state = fixture.show_state;
    notification_application_probe::capture(payload);
    if (state == DesktopNotificationShowState::submitted) return {state, {}};
    return {state, {DesktopNotificationError::transport, 1}};
}
DesktopNotificationResult desktop_notifications_remove_message(DesktopNotifications*,
                                                               DesktopNotificationActivation target) noexcept {
    if (fixture.removal_count < 64) fixture.removals[fixture.removal_count] = target;
    ++fixture.removal_count;
    return fixture.removal_result;
}
DesktopNotificationResult desktop_notifications_remove_channel(DesktopNotifications*, u64, u64 channel) noexcept {
    ++fixture.channel_removals;
    fixture.channel_removed = channel;
    return {};
}
DesktopNotificationResult desktop_notifications_remove_profile(DesktopNotifications*, u64) noexcept {
    ++fixture.profile_removals;
    return {};
}
DesktopNotificationResult desktop_notifications_setting(DesktopNotifications*, u32* setting) noexcept {
    *setting = 0;
    return {};
}
DesktopNotificationResult desktop_notifications_set_wake(DesktopNotifications*, const Waker&) noexcept { return {}; }
bool desktop_notifications_take_activation(DesktopNotifications*, DesktopNotificationActivation* activation) noexcept {
    if (!fixture.activation_count) return false;
    *activation = fixture.activations[0];
    for (u32 i = 1; i < fixture.activation_count; ++i) fixture.activations[i - 1] = fixture.activations[i];
    --fixture.activation_count;
    return true;
}
void desktop_notifications_discard_activations(DesktopNotifications*) noexcept {}
void desktop_notifications_release(DesktopNotifications*) noexcept {}

// The plugin host's send and mark read (src/app/plugins/pipeline_host.cpp), which a notification's Reply and Mark as
// Read take: the fake records them.
mc_status plugin_host_send(u64, const PluginSend& send) noexcept {
    auto& a = notification_application_probe::answered;
    ++a.sends;
    a.channel_id = send.channel_id;
    a.text_bytes = utf8_copy_truncated(a.text, send.text);
    return MC_OK;
}
mc_status plugin_host_mark_read(u64, u32 scope, u64 id) noexcept {
    auto& a = notification_application_probe::answered;
    a.reads += scope == MC_READ_CHANNEL;
    a.channel_id = id;
    return MC_OK;
}

// The notification audio worker (src/platform/audio/notification_audio.cpp), replaced at link time: it takes each
// request the fixture lets it, reports fixture.sound_status and records the epoch and switch of each reset.
NotificationAudioResult notification_audio_initialize(NotificationAudio* audio, const NotificationAudioConfig& config) noexcept {
    fixture.audio_gain = config.gain;
    fixture.audio_context = config.context;
    fixture.audio_epoch = config.initial_epoch;
    fixture.audio_enabled = config.enabled;
    audio->config = config;
    audio->initialized = true;
    return {};
}
bool notification_audio_can_accept(const NotificationAudio*, u32 needed) noexcept {
    const auto& state = fixture.sound_status;
    return state.enabled && !state.stopping && !state.worker_exited && state.queued <= kNotificationAudioQueueCapacity &&
        state.outstanding <= kNotificationAudioVoiceCapacity && needed <= kNotificationAudioQueueCapacity - state.queued &&
        needed <= kNotificationAudioVoiceCapacity - state.outstanding;
}
NotificationAudioResult notification_audio_submit(NotificationAudio*, const NotificationAudioRequest& request) noexcept {
    if (!fixture.sound_result.ok()) return fixture.sound_result;
    if (fixture.sound_count >= 64) return {NotificationAudioError::full_queue, 0};
    fixture.sounds[fixture.sound_count++] = {request.epoch, request.clip_id, request.gain};
    return {};
}
NotificationAudioResult notification_audio_reset(NotificationAudio*, u64 epoch, bool enabled) noexcept {
    fixture.audio_epoch = epoch;
    fixture.audio_enabled = enabled;
    return {};
}
NotificationAudioStatus notification_audio_status(const NotificationAudio*) noexcept { return fixture.sound_status; }
bool notification_audio_status_pending(const NotificationAudio*) noexcept { return true; }
NotificationAudioResult notification_audio_release(NotificationAudio* audio, u32) noexcept {
    reset_value(audio);
    return {};
}
} // namespace maicord

// The clock of the owner (notifications_fixture.hpp).
namespace maicord::notification_fixture {
u64 now() noexcept { return fixture.sound_now; }
} // namespace maicord::notification_fixture

namespace maicord {
namespace application_notifications_entry {
}
}
extern "C" __declspec(noreturn) void WINAPI maicord_application_notifications_tests_entry() noexcept {
    maicord::test_application_notifications(maicord::check);
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
