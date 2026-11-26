#include "../../support/test_output.hpp"
#include "../../support/account_module_fake.hpp"
#include "maicord/app/gateway/client.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/core/time.hpp"
#include "../../../src/app/notifications/notifications.hpp"
#include "../../../src/app/shell/state.hpp"
#include "../../../src/app/shell/window_state.hpp"
#include "../../../src/app/gateway/ready_projection.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "../../../src/app/account/account_ui_runtime.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/gateway_message_scratch.hpp"
#include "voice/voice.hpp"
#include "maicord/app/voice/connection_sound.hpp"
#include "maicord/platform/audio/notification_audio.hpp"
#include "maicord/platform/desktop/notification_identity.hpp"
#include "../../support/test_user_bank.hpp"

namespace maicord {
namespace notification_application_probe {
using namespace app_detail;
u32 taskbar_flashes;
// Text-to-speech: what was read aloud last, how often, and the switches the stubs below report.
char spoken[2048];
u32 spoken_bytes, speech_count;
bool tts_command = true, deafened;
struct Captured {
    DesktopNotificationActivation target;
    char title[256], body[1024];
    u32 title_bytes, body_bytes;
    bool silent;
};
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
    // What the fake audio worker took and reports, and the clock the owner reads.
    Sound sounds[64];
    NotificationAudioStatus sound_status;
    NotificationAudioResult sound_result;
    // The gain callback the owner configured (the whole NotificationAudioConfig has nonzero member defaults).
    NotificationAudioGain audio_gain;
    void* audio_context;
    u64 sound_now, audio_epoch;
    u32 sound_count;
    bool audio_enabled;
    GatewayClientEvent completion;
    MessageEventPumpConsumeResult consumed;
    u32 delivered, relationship_flags, navigation_calls;
    // The fake desktop: closed toast tags, withdrawn channels and the state each Show reports.
    DesktopNotificationActivation removals[64];
    DesktopNotificationResult removal_result;
    DesktopNotificationShowState show_state;
    u64 channel_removed;
    u32 removal_count, channel_removals, show_action;
    // The retention banks the owner holds (rows and index), the row banks it was given and the rows of the last one.
    // refuse_pages: 1 refuses the rows, 2 the index that follows granted rows.
    void* banks[8];
    u32 bank_count, row_banks, row_capacity, refuse_pages;
    bool relationship_known, hold_completion, sink_valid, auto_drain, enroll, index_next;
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
// The window state the window's events leave: shown, and active when `foreground`.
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
    application_notifications_gateway(&g_app, event, payload);
    f.consumed = message_event_pump_consume(&g_app.message_pump, event, payload);
    if(f.auto_drain && event.kind==GatewayClientEventKind::dispatch &&
        event.dispatch_kind==GatewayClientDispatchKind::message_create) application_notifications_drain(&g_app);
    return f.consumed.ok();
}
// A fresh owner, enrolled (the identity is present) unless `enrolled` is false.
bool initialize(bool enrolled = true) noexcept {
    application_notifications_release(&g_app);
    clear_bytes(&g_app, sizeof(g_app));
    focus(false);
    auto& f = fixture;
    f.delivered = f.relationship_flags = f.navigation_calls = 0;
    f.relationship_known = f.sink_valid = true; f.hold_completion = false;
    f.auto_drain = true; f.enroll = enrolled;
    f.sound_count=0; f.sound_now=0; f.sound_status={};
    f.sound_status.enabled=true; f.sound_result={};
    f.last = {}; f.completion = {}; f.consumed = {};
    f.removal_count=f.channel_removals=f.show_action=0; f.channel_removed=0; f.removal_result={};
    f.show_state=DesktopNotificationShowState::submitted;
    f.bank_count=f.row_banks=f.row_capacity=f.refuse_pages=0; f.index_next=false;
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
        !message_event_pump_set_state_store(&g_app.message_pump, &f.ui.chat_state, {f.guild_ids, 4}) ||
        !message_event_pump_set_user_store(&g_app.message_pump, &f.ui.user_store)) return false;
    message_event_pump_set_create_observer(&g_app.message_pump, application_notifications_message, &g_app);
    message_event_pump_set_read_badge(&g_app.message_pump, application_notifications_read_badge, &g_app);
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
bool snapshot(Utf8View settings_json) noexcept {
    auto& f = fixture;
    GatewayReady decoded{};
    if (!decode_ready(ready, &decoded)) return false;
    decoded.user_guild_settings = {settings_json, 0, JsonValueKind::object};
    const auto result = gateway_client_publish_notification_snapshot(decoded, {f.arrays, 4096}, {f.records, 4096},
        {f.payload, sizeof(f.payload)}, 10, 1000, publish, nullptr);
    return result.ok();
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
// The settings the owner holds; the owner exists from initialize() on.
const MessageNotificationStore& settings_store() noexcept { return *application_notifications_store(&g_app); }
// One drain that shows nothing: no copied intent is left.
bool drain_shows_nothing() noexcept {
    const u32 shown=fixture.delivered;
    application_notifications_drain(&g_app);
    return fixture.delivered==shown;
}
void sound_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    auto& f=fixture;
    check(initialize() && hydrate(),"notification audio: fake worker and production READY initialize without endpoint output");
    f.auto_drain=false;
    float gain{};
    check(f.audio_gain && f.audio_gain(f.audio_context,.4f,&gain) && gain==.4f,
        "notification audio: VM-created owner explicitly initializes worker volume to migrated100 percent");
    g_app.preferences.output_volume=200;application_notifications_settings_refresh(&g_app);
    check(f.audio_gain(f.audio_context,.4f,&gain) && gain==.8f,
        "notification audio: refreshed volume updates atomic bank independently of queued nominal gain");
    check(message(1000,2) && f.sound_count==1 && f.sounds[0].clip_id==1 && f.sounds[0].gain==.4f &&
        f.sounds[0].epoch==f.audio_epoch && !f.delivered &&
        application_notifications_next_wake(&g_app)==1000,
        "notification audio: popup fallback emits leading classic1 nominal gain before deferred Show");
    application_notifications_drain(&g_app);
    check(f.delivered==1 && f.sound_count==1,"notification audio: the shown popup adds no second sound");
    f.sound_now=100;
    check(message(1001,3) && f.sound_count==1 && application_notifications_next_wake(&g_app)==1000,
        "notification audio: burst retains trailing request rather than dropping all later message sounds");
    f.sound_now=999; application_notifications_drain(&g_app);
    check(f.sound_count==1,"notification audio: early host continuation cannot emit trailing sound");
    f.sound_now=1000; application_notifications_drain(&g_app);
    check(f.sound_count==2 && f.sounds[1].clip_id==1 && !application_notifications_next_wake(&g_app),
        "notification audio: exact H endpoint emits copied trailing clip once and retires deadline");
    f.sound_now=1001;
    check(message(1002,4) && f.sound_count==2 && application_notifications_next_wake(&g_app)==2001,
        "notification audio: immediate post-trailing call owns later debounce deadline");
    const u64 before_mute=f.audio_epoch;
    g_app.preferences.message_sounds_enabled=false;
    application_notifications_settings_refresh(&g_app);
    check(f.audio_epoch>before_mute && !application_notifications_next_wake(&g_app),
        "notification audio: device sound mute advances epoch and cancels H without purging PCM lifetime");
    f.sound_now=2001; application_notifications_drain(&g_app);
    check(f.sound_count==2 && f.delivered==3 && message(1003,5),
        "notification audio: muted pending sound cannot play while existing ordinary popup still continues");
    application_notifications_drain(&g_app);
    check(f.sound_count==2 && f.delivered==4,"notification audio: message1 disabled does not disable new ordinary popups");
    g_app.preferences.selected_message_sounds_enabled=true;
    const bool blurred_selected=message(1004,6,20);
    application_notifications_drain(&g_app);
    check(blurred_selected && f.delivered==4 && f.sound_count==2,
        "notification audio: blurred selected T ends ordinary popup flow even when shared message1 sound is muted");
    g_app.preferences.message_sounds_enabled=true;
    application_notifications_settings_refresh(&g_app);
    const bool main_selection=message(1005,7,20);
    application_notifications_drain(&g_app);
    check(main_selection && f.sound_count==3 && f.sounds[2].clip_id==2 && f.delivered==4,
        "notification audio: blurred original main selection emits direct message3 and no ordinary popup");
    focus(true);
    check(message(1006,8,20) && f.sound_count==4 && f.sounds[3].clip_id==2,
        "notification audio: focused selected sound is direct despite ordinary selected-channel suppression");
    check(dispatch(utf8_literal("THREAD_CREATE"),utf8_literal(R"({"id":"30","guild_id":"10","parent_id":"21","type":11,"name":"selected","thread_metadata":{"archived":false},"member":{"id":"30","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":8}})")) &&
        chat_state_store_select_channel(&f.ui.chat_state,30).ok(),"notification audio: real selected thread NONE fixture prepares normalized type21 split");
    g_app.preferences.message_sounds_enabled=false; application_notifications_settings_refresh(&g_app);
    g_app.preferences.message_sounds_enabled=true; application_notifications_settings_refresh(&g_app);
    f.sound_now=5000;
    const u32 before_type21=f.sound_count;
    check(message(1007,9,30,utf8_literal("\"thread starter\""),2,{},utf8_literal("Peer"),0,21) &&
        f.sound_count==before_type21+2 && f.sounds[before_type21].clip_id==2 && f.sounds[before_type21+1].clip_id==1,
        "notification audio: type21 uses original main selection for direct3 and normalized parent for ordinary1 plus popup");
    application_notifications_drain(&g_app);
    check(f.last.target.channel_id==30 && f.last.target.message_id==1007,
        "notification audio: type21 activation retains original thread despite parent policy");
    const u32 before_thread=f.sound_count;
    const bool joined_none=message(1008,10,30);
    const u32 thread_shows=f.delivered;
    application_notifications_drain(&g_app);
    check(joined_none && f.sound_count==before_thread+1 && f.sounds[before_thread].clip_id==2 && f.delivered==thread_shows,
        "notification audio: selected generic sound ignores joined-thread NONE while ordinary p rejects it");
    check(initialize(false) && hydrate(),"notification audio: an owner without the desktop identity starts");
    f.auto_drain=false;
    g_app.preferences.selected_message_sounds_enabled=false;
    f.sound_now=7000;
    const u32 before_missing=f.sound_count;
    check(message(1009,11) && f.sound_count==before_missing+1 && f.sounds[before_missing].clip_id==1 &&
        application_notifications_next_wake(&g_app)==8000,
        "notification audio: missing popup identity requests fallback H instead of desktop NEVER direct route");
    f.sound_now=7001;check(message(1010,12) && f.sound_count==before_missing+1,
        "notification audio: identity-suppressed popup fallback preserves trailing H semantics");
    g_app.preferences.desktop_enabled=false;
    check(message(1011,13) && message(1012,14) && f.sound_count==before_missing+3 &&
        f.sounds[before_missing+1].clip_id==1 && f.sounds[before_missing+2].clip_id==1,
        "notification audio: explicit desktop NEVER emits both direct message1 requests without H coalescing");
    f.sound_status.queued=kNotificationAudioQueueCapacity;f.sound_status.outstanding=kNotificationAudioVoiceCapacity;
    check(!application_notifications_can_pop(&g_app) && !application_notifications_gateway_pending(&g_app) &&
        !application_notifications_next_wake(&g_app),
        "notification audio: full worker capacity blocks pre-pop but supplies no spinning Gateway or timer work");
    f.sound_status.queued=31;f.sound_status.outstanding=63;
    check(!application_notifications_gateway_pending(&g_app) && !application_notifications_can_pop(&g_app),
        "notification audio: one restored slot is insufficient for worst-case two-route pre-pop reservation");
    f.sound_status.queued=30;f.sound_status.outstanding=62;
    check(application_notifications_gateway_pending(&g_app) && application_notifications_can_pop(&g_app) &&
        !application_notifications_gateway_pending(&g_app) && application_notifications_next_wake(&g_app)==8000,
        "notification audio: worker capacity wake restores two-route Gateway admission and retained H deadline");
    f.sound_now=8000; application_notifications_drain(&g_app);
    check(f.sound_count==before_missing+4,"notification audio: deferred capacity never destroys trailing H intent");
    f.sound_status.queued=32;f.sound_status.outstanding=64;
    check(!application_notifications_can_pop(&g_app),"notification audio: held Gateway prepares mute-resume regression");
    g_app.preferences.message_sounds_enabled=false;application_notifications_settings_refresh(&g_app);
    check(application_notifications_gateway_pending(&g_app) && application_notifications_can_pop(&g_app) &&
        !application_notifications_gateway_pending(&g_app),
        "notification audio: muting a full worker retains Gateway resumption until successful pre-pop without new input");
    g_app.preferences.message_sounds_enabled=true;application_notifications_settings_refresh(&g_app);
    check(!application_notifications_can_pop(&g_app),"notification audio: held Gateway prepares terminal-exit wake regression");
    f.sound_status.worker_exited=true;
    application_notifications_wake(&g_app);application_notifications_drain(&g_app);
    check(application_notifications_gateway_pending(&g_app),
        "notification audio: terminal-exit wake keeps held Gateway resumable after status observation");
    check(application_notifications_can_pop(&g_app) &&
        !application_notifications_gateway_pending(&g_app) && !application_notifications_next_wake(&g_app),
        "notification audio: terminal worker exit disables only audio instead of permanently stalling Gateway");
    check(message(1013,15) && f.sound_count==before_missing+4,"notification audio: failed worker is not relaunched behind normal message admission");

    check(initialize() && hydrate(),"notification audio: fresh fake owner prepares metadata-specific restrictions");
    f.auto_drain=false;
    const bool own_interaction=message(1050,2,21,utf8_literal("\"hello\""),2,utf8_literal(",\"activity_instance\":null,\"interaction\":{\"id\":\"9\",\"type\":2,\"name\":\"command\",\"user\":{\"id\":\"1\",\"username\":\"self\"}}"));
    application_notifications_drain(&g_app);
    check(own_interaction && !f.sound_count && !f.delivered,
        "notification audio: explicit null activity instance plus own legacy interaction suppresses ordinary lx");
    const bool changelog=message(1051,3,21,utf8_literal("\"hello\""),2,{},utf8_literal("Peer"),0,47) && !f.sound_count &&
        message(1052,4,21,utf8_literal("\"hello\""),2,utf8_literal(",\"changelog_id\":\"9\""),utf8_literal("Peer"),0,47);
    application_notifications_drain(&g_app);
    check(changelog && !f.sound_count && !f.delivered,
        "notification audio: missing changelog ID rejects and unknown latest-ID match stays incomplete");
    f.sound_result={NotificationAudioError::full_queue,0};
    const bool refused=message(1053,5);
    f.sound_result={}; f.sound_now=5000;
    check(refused && message(1054,6) && !f.sound_count,
        "notification audio: a refused submit turns audio off, so a later message plays no sound");
    const u64 failure_epoch=f.audio_epoch;
    g_app.preferences.message_sounds_enabled=false;application_notifications_settings_refresh(&g_app);
    check(f.audio_epoch>failure_epoch && !f.audio_enabled,
        "notification audio: mute still resets the worker's epoch after a refused submit");
    check(initialize() && hydrate(),"notification audio: fresh fake owner prepares terminal Show failure branch");
    f.auto_drain=false;
    f.show_state=DesktopNotificationShowState::retry_required;
    check(message(1100,2) && f.sound_count==1,"notification audio: retry fixture retains initial fallback leading sound");
    application_notifications_drain(&g_app);
    check(f.delivered==1 && f.sound_count==1,
        "notification audio: first native retry carries copied sound epoch and does not request failure fallback yet");
    f.sound_now=1000; application_notifications_drain(&g_app);
    check(f.delivered==2 && f.sound_count==2 &&
        f.sounds[1].clip_id==1,"notification audio: terminal retry failure requests a distinct second H invocation at its current clock");
    f.sound_now=2000;application_notifications_drain(&g_app);
    check(f.sound_count==2 && f.delivered==2,
        "notification audio: failure fallback single leading invocation has no synthetic trailing duplicate or third Show");
    check(message(1101,3),"notification audio: copied old-epoch sound prepares late terminal failure");
    const u32 before_epoch=f.sound_count;
    g_app.preferences.message_sounds_enabled=false;application_notifications_settings_refresh(&g_app);
    g_app.preferences.message_sounds_enabled=true;application_notifications_settings_refresh(&g_app);
    f.show_state=DesktopNotificationShowState::failed;
    application_notifications_drain(&g_app);
    check(f.sound_count==before_epoch,"notification audio: canceled old sound epoch cannot reenter H on later popup failure");
    f.sound_now=2100; check(message(1102,4),"notification audio: leading sound prepares resume retained pending request");
    f.sound_now=2200; check(message(1103,5),"notification audio: second sound prepares H trailing request");
    const u64 resume_epoch=f.audio_epoch;
    const u64 resume_due=application_notifications_next_wake(&g_app);
    check(lifecycle(GatewayClientEventKind::reconnecting) && !application_notifications_next_wake(&g_app) &&
        lifecycle(GatewayClientEventKind::resumed) && f.audio_epoch==resume_epoch &&
        application_notifications_next_wake(&g_app)==resume_due,
        "notification audio: reconnect suppresses host timers while RESUMED retains epoch and H intent");
    check(hydrate(ready,1) && f.audio_epoch>resume_epoch &&
        !application_notifications_next_wake(&g_app),"notification audio: READY advances epoch and clears prior trailing request");
    f.sound_now=3000;check(message(1104,2),"notification audio: post-READY sound prepares account stop ownership barrier");
    const u64 stop_epoch=f.audio_epoch;
    f.sound_status.queued=32;f.sound_status.outstanding=64;
    check(!application_notifications_can_pop(&g_app),"notification audio: held full Gateway prepares account invalidation");
    f.sound_status.worker_exited=true;application_notifications_wake(&g_app);application_notifications_drain(&g_app);
    check(application_notifications_gateway_pending(&g_app),"notification audio: observed failure retains held input before account invalidation");
    application_notifications_account_stop(&g_app);
    check(f.audio_epoch>stop_epoch && !application_notifications_next_wake(&g_app) &&
        !application_notifications_gateway_pending(&g_app),
        "notification audio: account stop cancels sound epoch and releases held Gateway input");
    application_notifications_release(&g_app);
}
void voice_sound_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    auto& f=fixture;
    using S=VoiceConnectionSound;
    check(initialize() && hydrate(),"voice connection sounds: fake worker and READY initialize");
    f.auto_drain=false;
    g_app.preferences.message_sounds_enabled=false; application_notifications_settings_refresh(&g_app);
    application_notifications_voice_sound(&g_app,S::join,100);
    check(!f.audio_enabled && !f.sound_count,
        "voice connection sounds: with message and voice sounds off the worker is off and a join plays nothing");
    application_notifications_voice_sounds(&g_app,true);
    const u64 on_epoch=f.audio_epoch;
    const bool on_enabled=f.audio_enabled;
    application_notifications_voice_sound(&g_app,S::join,100);
    application_notifications_voice_sound(&g_app,S::leave,100);
    application_notifications_voice_sound(&g_app,S::interrupted,50);
    check(on_enabled && f.sound_count==3 && f.sounds[0].clip_id==3 && f.sounds[1].clip_id==4 &&
        f.sounds[2].clip_id==5 && f.sounds[0].gain==.4f && f.sounds[1].gain==.4f && f.sounds[2].gain==.2f &&
        f.sounds[0].epoch==on_epoch,
        "voice connection sounds: they keep the worker on and play clips 3 to 5 at the connection sound volume");
    check(message(2000,2) && f.sound_count==3,"voice connection sounds: message sounds stay off while voice sounds play");
    application_notifications_voice_sound(&g_app,S::leave,0);
    application_notifications_voice_sound(&g_app,S::none,100);
    g_app.preferences.streamer_mode=true;
    application_notifications_voice_sound(&g_app,S::leave,100);
    g_app.preferences.streamer_mode=false;
    f.sound_status.queued=kNotificationAudioQueueCapacity;
    application_notifications_voice_sound(&g_app,S::leave,100);
    f.sound_status.queued=0;
    check(f.sound_count==3,
        "voice connection sounds: volume zero, Streamer Mode and a full worker play nothing and keep audio on");
    check(hydrate(ready,1) && f.audio_enabled,
        "voice connection sounds: READY keeps the worker on for them while message sounds are off");
    application_notifications_voice_sounds(&g_app,false);
    application_notifications_voice_sound(&g_app,S::join,100);
    check(!f.audio_enabled && f.sound_count==3,
        "voice connection sounds: when they are off the worker is off and nothing plays");
    g_app.preferences.message_sounds_enabled=true; application_notifications_settings_refresh(&g_app);
    const u64 epoch=f.audio_epoch;
    application_notifications_voice_sounds(&g_app,true);
    application_notifications_voice_sound(&g_app,S::join,100);
    check(f.audio_epoch==epoch && f.sound_count==4 &&
        f.sounds[3].epoch==epoch && f.sounds[3].clip_id==3,
        "voice connection sounds: the switch does not cancel message sounds while those keep the worker on");
    application_notifications_release(&g_app);
}

// Retention allocation failure is visible to the user through the status line.
bool notification_unavailable() noexcept {
    return utf8_equal(application_notifications_status(&g_app), utf8_literal("Notifications are unavailable right now."));
}
bool retention_channel(u64 channel) noexcept {
    auto& f=fixture;
    ProtocolWriter w{{reinterpret_cast<u8*>(f.header),sizeof(f.header)},0};
    return protocol_writer_append_literal(&w,"{\"id\":\"") && protocol_writer_append_u64(&w,channel) &&
        protocol_writer_append_literal(&w,"\",\"guild_id\":\"10\",\"type\":0,\"name\":\"retained\",\"nsfw\":false,\"permission_overwrites\":[]}") &&
        dispatch(utf8_literal("CHANNEL_CREATE"),{f.header,w.used});
}
// Sends `count` messages of `type` to `channel`, with ids and sequences counting up from `id` and `sequence`.
bool burst(u64 channel,u64 id,u64 sequence,u32 count,u16 type=0) noexcept {
    bool sent=true;
    for(u32 i=0;i<count;++i)
        sent=message(id+i,sequence+i,channel,utf8_literal("\"hello\""),2,{},utf8_literal("Peer"),0,type) && sent;
    return sent;
}
// The desktop closed `count` toast tags, the last one of `message_id` in `channel` of `profile`.
bool retired(u32 count,u64 profile,u64 channel,u64 message_id) noexcept {
    const auto& f=fixture;
    return f.removal_count==count && f.removals[count-1].profile_id==profile && f.removals[count-1].channel_id==channel &&
        f.removals[count-1].message_id==message_id;
}
void retention_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    auto& f=fixture;
    check(initialize() && hydrate(ready,1) && !f.row_banks && !f.bank_count,
        "notification retention: initialization and READY allocate no ledger");
    g_app.preferences.message_sounds_enabled=false; application_notifications_settings_refresh(&g_app);
    check(burst(21,2000,2,20) && f.delivered==20 && f.last.silent && !f.removal_count && f.row_banks==1 &&
        f.row_capacity==16 && f.bank_count==2,
        "notification retention: exactly20 successful silent Shows keep one 16-channel ledger and retire nothing");
    f.removal_result={DesktopNotificationError::transport,5};
    check(message(2020,22) && retired(1,77,21,2000),
        "notification retention: 21st success retires the oldest toast even when native tag close fails");
    f.show_state=DesktopNotificationShowState::failed;
    check(message(2021,23) && f.removal_count==1,"notification retention: failed Show excludes successful ledger");
    f.auto_drain=false; f.show_state=DesktopNotificationShowState::retry_required;
    check(message(2022,24) && f.removal_count==1,"notification retention: pending queue intent excludes successful ledger");
    const u32 shows=f.delivered;
    application_notifications_drain(&g_app);
    check(f.delivered==shows+1 && f.removal_count==1,"notification retention: first native retry excludes successful ledger");
    f.show_state=DesktopNotificationShowState::submitted;
    application_notifications_drain(&g_app); f.auto_drain=true;
    check(f.delivered==shows+2 && retired(2,77,21,2001),
        "notification retention: successful retry appends once and evicts one FIFO ticket");
    const u32 delivered=f.delivered, withdrawn=f.channel_removals;
    application_notifications_ack(&g_app,21);
    check(f.channel_removals==withdrawn+1 && f.channel_removed==21 && message(2005,25) && f.delivered==delivered,
        "notification retention: channel ACK withdraws its toasts without clearing receive replay state");
    check(message(2030,26) && f.delivered==delivered+1 && f.removal_count==2,
        "notification retention: channel ACK deletes the success owner, so the next success retires nothing");
    const bool selected=chat_state_store_select_channel(&f.ui.chat_state,21).ok();
    application_notifications_selection(&g_app); application_notifications_drain(&g_app);
    check(selected && f.channel_removals==withdrawn+2 && f.channel_removed==21,
        "notification retention: selecting a channel withdraws its toasts at the next drain");
    check(message(2031,27),"notification retention: blurred selected channel prepares focused ACK");
    focus(true); application_notifications_selection(&g_app); application_notifications_drain(&g_app);
    check(f.channel_removals==withdrawn+3 && f.channel_removed==21,
        "notification retention: regained focus withdraws the selected channel's toasts independently of Seen");

    check(initialize() && hydrate(ready,1) && message(2100,2) && hydrate(ready,1) && message(2100,2) && f.delivered==2,
        "notification retention: same-profile READY resets ingress, so the same message shows again");
    check(burst(21,2101,3,18) && hydrate(ready,1) && !f.removal_count && message(2100,2) && retired(1,77,21,2100),
        "notification retention: READY keeps duplicate opaque tags, so the 21st success retires the first one");
    g_app.account.status.profile_id=88;
    check(hydrate(ready,1) && !f.bank_count && message(2200,2) && f.row_banks==2 && f.row_capacity==16,
        "notification retention: native profile change frees prior private success metadata");

    check(initialize() && hydrate(ready,1) && message(2300,2),"notification retention: first success prepares geometric growth");
    bool populated=true;
    for(u32 i=0;i<15;++i) populated=retention_channel(100+i) && message(2301+i,3+i,100+i) && populated;
    check(populated && f.row_banks==1 && f.row_capacity==16 && !f.removal_count,
        "notification retention: separate successful channels fill initial geometry without global FIFO eviction");
    f.refuse_pages=1;
    check(message(2400,18) && retention_channel(115) && message(2316,19,115),
        "notification retention: existing channel and new capacity demand exercise isolated allocation failure");
    check(f.delivered==17 && f.bank_count==2 && notification_unavailable() && application_notifications_can_pop(&g_app),
        "notification retention: failed growth keeps both banks; existing capacity works and failed intent retires before Show");
    f.refuse_pages=2;
    check(message(2317,20,115) && f.delivered==17 && f.row_banks==2 && f.bank_count==2,
        "notification retention: second-bank OOM frees replacement rows while preserving the old banks");
    f.refuse_pages=0;
    check(message(2318,21,115) && f.delivered==18 && f.last.target.message_id==2318 && f.row_capacity==32 &&
        f.bank_count==2,
        "notification retention: recovered geometric growth replaces both banks and shows the next message, no refused one");
    check(hydrate(ready,1) && burst(21,2401,2,18) && !f.removal_count && message(2419,20) && retired(1,77,21,2300),
        "notification retention: rebind and a READY omitting historical channels keep their tickets");
    bool historical=true;
    for(u32 i=0;i<16;++i) historical=retention_channel(200+i) && message(2420+i,21+i,200+i) && historical;
    check(historical && f.row_capacity==64 && f.removal_count==1 && f.ui.chat_state.channel_count<33,
        "notification retention: historical success owners grow beyond current channel-store capacity without global eviction");
    application_notifications_account_stop(&g_app);
    check(!f.bank_count,"notification retention: account stop frees both successful metadata banks");

    check(initialize() && hydrate(ready,1),"notification retention: full queue prepares pre-Show OOM fallback");
    f.auto_drain=false; f.refuse_pages=1;
    check(burst(21,2500,2,32) && !application_notifications_can_pop(&g_app),
        "notification retention: deferred burst reaches existing full display queue");
    f.sound_now=2000;
    for(u32 i=0;i<32;++i) application_notifications_drain(&g_app);
    check(!f.delivered && !f.row_banks && notification_unavailable() && application_notifications_can_pop(&g_app) &&
        f.sound_count==3 && application_notifications_next_wake(&g_app)==3000,
        "notification retention: preflight OOM retires every full-queue intent with no untracked Show and preserves trailing failure fallback");
    f.sound_now=3000; application_notifications_drain(&g_app);
    check(f.sound_count==4 && f.sounds[3].clip_id==1 && !application_notifications_next_wake(&g_app),
        "notification retention: failed preflight fallback consumes normal H deadline without polling or blocking ingress");
    f.refuse_pages=0; application_notifications_drain(&g_app); f.auto_drain=true;
    check(!f.delivered && message(2600,34) && f.delivered==1 && f.row_banks==1 && f.bank_count==2,
        "notification retention: allocation recovery admits and tracks next success, and no refused intent stays queued");

    check(initialize() && hydrate(ready,1) && dispatch(utf8_literal("THREAD_CREATE"),
        utf8_literal(R"({"id":"30","guild_id":"10","parent_id":"21","type":11,"name":"starter","thread_metadata":{"archived":false},"member":{"id":"30","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":8}})")) &&
        message(2700,2,30,utf8_literal("\"thread starter\""),2,{},utf8_literal("Peer"),0,21),
        "notification retention: a thread starter in a joined NONE thread prepares the thread ledger");
    application_notifications_ack(&g_app,21);
    check(dispatch(utf8_literal("MESSAGE_DELETE"),utf8_literal(R"({"id":"2700","channel_id":"30","guild_id":"10"})")) &&
        burst(30,2701,3,19,21) && !f.removal_count && message(2720,22,30,utf8_literal("\"hello\""),2,{},utf8_literal("Peer"),0,21) &&
        retired(1,77,30,2700),
        "notification retention: normalized parent policy retains the actual thread, which parent ACK and message deletion leave");
    const u32 thread_withdrawals=f.channel_removals;
    check(dispatch(utf8_literal("CHANNEL_DELETE"),utf8_literal(R"({"id":"30","guild_id":"10","type":11})")) &&
        f.channel_removals==thread_withdrawals+1 && f.channel_removed==30,
        "notification retention: existing stronger native channel-delete ACK withdraws the thread's toasts");
    for(u32 action=1;action<=5;++action) {
        bool prepared=initialize() && hydrate(ready,1) && message(2800,2);
        f.auto_drain=false; f.show_action=action;
        prepared=message(2801,3) && prepared; application_notifications_drain(&g_app);
        // A profile id changed under the running session (4) closes the shown toast at once and keeps 2800.
        const bool closed=action==4?retired(1,77,21,2801):!f.removal_count;
        if(action==4) g_app.account.status.profile_id=77;
        const u32 shown=f.delivered, kept=action==4?1:0;
        application_notifications_drain(&g_app);
        f.auto_drain=true;
        check(prepared && closed && f.delivered==shown && hydrate(ready,1) && burst(21,2810,2,20-kept) &&
            f.removal_count==kept && message(2830,22) && retired(kept+1,action==5?88:77,21,action==4?2800:2810),
            "notification retention: reentrant ACK/account-stop/READY/profile-change during Show retires canceled whole-channel history without stale append or loss of the next profile's history");
    }
    application_notifications_account_stop(&g_app); application_notifications_release(&g_app);
}

}

// Notification controls: the account's own DND choice and local setting
// projections apply before any server echo.
void controls_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f = fixture;
    if (!initialize() || !hydrate(ready, 10)) { check(false, "notification controls: fixture hydrates"); return; }
    const u32 base = f.delivered;
    // The session publishes the user's choice at once (application_self_status_publish).
    void* const instance = g_app.account.instance;
    g_app.account.instance = &f;
    g_account_fake.self_status_snapshot = [](void*) noexcept {
        GatewayClientSelfStatusSnapshot dnd{};
        dnd.authoritative = true;
        dnd.status = GatewayUserStatus::dnd;
        return dnd;
    };
    const u32 flashes = taskbar_flashes;
    check(message(900, 100) && f.delivered == base && taskbar_flashes == flashes,
        "notification controls: the account's own Do Not Disturb choice silences popups and taskbar flashes at once");
    g_account_fake.self_status_snapshot = nullptr;
    g_app.account.instance = instance;
    check(message(901, 101) && f.delivered == base + 1 && taskbar_flashes == flashes + 1,
        "notification controls: leaving Do Not Disturb resumes notifications");
    MessageNotificationSetting muted{};
    muted.muted = true;
    muted.fields = notification_muted | notification_mute_end;
    muted.mute_end_ms = clock_unix_milliseconds() + 3'600'000;
    check(application_notifications_project(&g_app, 10, 0, muted) && message(902, 102) && f.delivered == base + 1,
        "notification controls: a locally projected server mute suppresses before the settings echo");
    muted.mute_end_ms = clock_unix_milliseconds() - 1;
    check(application_notifications_project(&g_app, 10, 0, muted) && message(903, 103) && f.delivered == base + 2,
        "notification controls: an expired timed mute no longer suppresses");
    MessageNotificationSetting channel{};
    channel.muted = true;
    channel.fields = notification_muted | notification_mute_end;
    check(application_notifications_project(&g_app, 10, 21, channel) && message(904, 104) && f.delivered == base + 2 &&
              message_notifications_override(*application_notifications_store(&g_app), 10, 21),
        "notification controls: a muted channel inside an unmuted server stays silent");
    channel.muted = false;
    check(application_notifications_project(&g_app, 10, 21, channel) && message(905, 105) && f.delivered == base + 3,
        "notification controls: unmuting the channel resumes notifications");
    MessageNotificationSetting nothing{};
    nothing.level = MessageNotificationLevel::none;
    nothing.fields = notification_level;
    check(application_notifications_project(&g_app, 10, 21, nothing) && message(906, 106) && f.delivered == base + 3,
        "notification controls: Nothing on a channel suppresses its messages");
    MessageNotificationSetting inherit{};
    inherit.level = MessageNotificationLevel::inherit;
    inherit.fields = notification_level;
    check(application_notifications_project(&g_app, 10, 21, inherit) &&
              message(907, 107, 21, utf8_literal("\"done\""), 7,
                      utf8_literal(R"(,"interaction_metadata":{"id":"9","type":2,"user":{"id":"3","username":"Other"}},"interaction":{"id":"9","type":2,"name":"command","user":{"id":"3","username":"Other"}})"),
                      utf8_literal("Bot")) &&
              f.delivered == base + 4,
        "notification controls: a reply to another member's interaction notifies");
    const u32 shown_flashes = taskbar_flashes;
    g_app.preferences.desktop_enabled = false;
    check(message(908, 108) && f.delivered == base + 4 && taskbar_flashes == shown_flashes,
        "notification controls: without desktop notifications nothing pops up or flashes");
    g_app.preferences.desktop_enabled = true;
    check(message(909, 109) && f.delivered == base + 5 && taskbar_flashes == shown_flashes + 1,
        "notification controls: a shown popup flashes the taskbar");
    application_notifications_release(&g_app);
}
// Direct messages: 40 one-to-one, 41 group, 42 muted one-to-one. READY
// restores DM 43's unread count from its read state.
constexpr auto dm_ready = utf8_literal(R"({"v":9,"user":{"id":"1","username":"self"},"session_id":"notification-fixture","resume_gateway_url":"wss://gateway.discord.gg","users":[{"id":"2","username":"Peer"},{"id":"3","username":"Other"}],"guilds":[{"id":"10","name":"Guild","owner_id":"99","default_message_notifications":0,"joined_at":"2026-10-01T00:00:00Z","roles":[{"id":"10","name":"@everyone","permissions":"68608"}],"members":[{"user":{"id":"1","username":"self"},"roles":[]}],"channels":[{"id":"20","type":0,"name":"selected","permission_overwrites":[]},{"id":"21","type":0,"name":"other","permission_overwrites":[]}],"threads":[]}],"private_channels":[{"id":"40","type":1,"recipient_ids":["2"],"last_message_id":"40"},{"id":"41","type":3,"recipient_ids":["2","3"],"owner_id":"2","name":"Group","last_message_id":"41"},{"id":"42","type":1,"recipient_ids":["3"],"last_message_id":"42"},{"id":"43","type":1,"recipient_ids":["3"],"last_message_id":"4300"}],"read_state":{"entries":[{"id":"43","last_message_id":"4200","mention_count":2}],"partial":false,"version":1},"user_guild_settings":{"entries":[{"guild_id":"10","message_notifications":1,"muted":false,"channel_overrides":[]},{"guild_id":null,"message_notifications":3,"muted":false,"channel_overrides":[{"channel_id":"42","muted":true,"message_notifications":3}]}],"partial":false,"version":10},"notification_settings":{"flags":0},"user_settings_proto":""})");
void dm_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f=fixture;
    const auto dm=[&](u64 id) noexcept {return chat_state_store_find_channel(f.ui.chat_state,id);};
    const auto unread=[&](u64 id) noexcept {return dm(id)&&chat_state_store_channel_unread(f.ui.chat_state,*dm(id));};
    check(initialize() && hydrate(dm_ready),"dm: READY with conversations hydrates");
    check(dm(43)&&dm(43)->mention_count==2&&unread(43)&&dm(40)&&!dm(40)->mention_count&&!unread(40),
        "dm: READY read state restores a conversation's unread count");
    check(message(4001,11,40)&&dm(40)->mention_count==1&&unread(40)&&!(dm(40)->read_flags&4u),
        "dm: every unmuted direct message counts as a full mention");
    check(f.delivered==1&&f.last.target.channel_id==40&&f.sound_count==1&&f.sounds[0].clip_id==1,
        "dm: a direct message without a ping shows a toast and plays the message sound");
    f.sound_now=10'000;
    check(message(4101,12,41)&&dm(41)->mention_count==1&&unread(41)&&f.delivered==2&&
        f.last.target.channel_id==41&&f.sound_count==2,
        "dm: a group conversation message counts, notifies and sounds");
    check(message(4102,13,41,utf8_literal("\"\""),3,{},utf8_literal("Other"),0,2)&&dm(41)->mention_count==1&&f.delivered==2,
        "dm: a recipient removal in a group conversation never counts or notifies");
    f.sound_now=20'000;
    check(message(4201,14,42)&&!dm(42)->mention_count&&f.delivered==2&&f.sound_count==2,
        "dm: a muted conversation neither counts nor notifies ordinary messages");
    check(dispatch(utf8_literal("MESSAGE_CREATE"),utf8_literal(R"({"id":"4202","channel_id":"42","type":0,"author":{"id":"3","username":"Other","public_flags":0},"content":"hi","timestamp":"2026-10-02T00:00:00Z","mention_everyone":false,"mentions":[{"id":"1","username":"self"}],"mention_roles":[]})"),15)&&
        dm(42)->mention_count==1&&f.delivered==2&&f.sound_count==2,
        "dm: a muted conversation counts a real ping without a toast or sound");
    check(message(4003,16,40,utf8_literal("\"mine\""),1,{},utf8_literal("self"))&&!dm(40)->mention_count&&
        dm(40)->last_read_message_id==4003&&!unread(40)&&f.delivered==2&&f.sound_count==2,
        "dm: the user's own message reads the conversation without a toast or sound");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgcKBQoDZG5k"}})")),
        "dm: Do Not Disturb arrives");
    f.sound_now=30'000;
    check(message(4004,17,40)&&dm(40)->mention_count==1&&f.delivered==2&&f.sound_count==2,
        "dm: Do Not Disturb keeps the badge but silences toast and sound");
    check(global(utf8_literal(R"({"partial":false,"settings":{"type":1,"proto":"WgIKAA=="}})")),
        "dm: Do Not Disturb ends");
    check(chat_state_store_select_channel(&f.ui.chat_state,40).ok(),"dm: conversation opens");
    focus(true);
    g_app.preferences.selected_message_sounds_enabled=false;
    f.sound_now=40'000;
    check(message(4005,18,40)&&f.delivered==2&&f.sound_count==2,
        "dm: the focused open conversation shows no toast and no sound");
    g_app.preferences.selected_message_sounds_enabled=true;
    f.sound_now=50'000;
    check(message(4006,19,40)&&f.delivered==2&&f.sound_count==3&&f.sounds[2].clip_id==2,
        "dm: the focused open conversation plays only the selected-channel sound when enabled");
    focus(false);
    check(chat_state_store_select_channel(&f.ui.chat_state,20).ok()&&message(4007,20,40)&&f.delivered==3&&
        f.last.target.channel_id==40,
        "dm: an unfocused conversation shows a toast");
    const u32 withdrawn=f.channel_removals;
    check(dispatch(utf8_literal("MESSAGE_ACK"),utf8_literal(R"({"channel_id":"40","message_id":"4007","version":2})"),21)&&
        !dm(40)->mention_count&&!unread(40)&&f.channel_removals==withdrawn+1&&f.channel_removed==40,
        "dm: an ack clears the conversation badge and withdraws its toasts");
    check(dispatch(utf8_literal("MESSAGE_ACK"),utf8_literal(R"({"channel_id":"43","message_id":"4300","version":3})"),22)&&
        !dm(43)->mention_count&&!unread(43),"dm: an ack clears a READY-restored conversation count");
    // Mark a pending message request: it never holds a count.
    check(private_channel_store_set_request(&f.ui.private_channel_store,40,private_request_pending)&&
        message(4008,23,40)&&!dm(40)->mention_count,"dm: a message request never holds a mention count");
    check(dispatch(utf8_literal("MESSAGE_CREATE"),utf8_literal(R"({"id":"4103","channel_id":"41","type":0,"author":{"id":"3","username":"Other","avatar":"not-a-hash","public_flags":0},"content":"hi","timestamp":"2026-10-02T00:00:00Z","mention_everyone":false,"mentions":[],"mention_roles":[]})"),24)&&
        dm(41)->last_message_id==4103&&dm(41)->mention_count==2&&g_app.message_pump.hydration_skipped==1,
        "dm: an author the user cache rejects still counts the message");
    // Without a DM settings row, an unrelated server's incomplete settings
    // leave conversations known.
    constexpr auto no_dm_row=utf8_literal(R"({"entries":[{"guild_id":"10","message_notifications":1,"muted":false,"channel_overrides":[]}],"partial":false,"version":10})");
    check(initialize()&&hydrate(dm_ready,10,false,no_dm_row)&&
        settings(utf8_literal(R"({"guild_id":"11","message_notifications":9})"))&&
        !application_notifications_store(&g_app)->complete,"dm: another server's settings become incomplete");
    check(message(4009,21,40)&&dm(40)->mention_count==1&&f.delivered==1&&f.sound_count==1,
        "dm: conversations still count and notify while other settings are incomplete");
    application_notifications_release(&g_app);
}
void speech_regressions(void(*check)(bool,const char*) noexcept) noexcept {
    using namespace notification_application_probe;
    using namespace app_detail;
    auto& f=fixture;
    const auto last=[](Utf8View expected) noexcept { return utf8_equal({spoken,spoken_bytes},expected); };
    check(initialize()&&hydrate(),"speech: production READY initializes with channel 20 selected");
    g_app.preferences.desktop_enabled=false;g_app.preferences.message_sounds_enabled=false;
    speech_count=0;tts_command=true;deafened=false;
    check(message(4000,30,20,utf8_literal("\"hello\""),2,utf8_literal(",\"tts\":true"))&&speech_count==1&&
              last(utf8_literal("Peer said hello")),
          "speech: a /tts message in the selected channel is read as \"{name} said {text}\"");
    check(message(4001,31,21,utf8_literal("\"elsewhere\""),2,utf8_literal(",\"tts\":true"))&&speech_count==1,
          "speech: a /tts message in another channel stays silent");
    tts_command=false;
    check(message(4002,32,20,utf8_literal("\"muted\""),2,utf8_literal(",\"tts\":true"))&&speech_count==1,
          "speech: the /tts playback switch off keeps /tts messages silent");
    tts_command=true;
    check(message(4003,33,20,utf8_literal("\"plain\""))&&speech_count==1,
          "speech: ordinary messages stay silent while Speak all messages out loud is Never");
    g_app.preferences.speak_messages=client_speak_messages_all;
    check(message(4004,34,21,utf8_literal("\"<@2> look\""))&&speech_count==2&&last(utf8_literal("Peer said @Peer look")) &&
              message(4005,35,21,utf8_literal("\"mine\""),1,{},utf8_literal("self"))&&speech_count==2,
          "speech: For all channels reads others' messages anywhere, mentions by name, never your own");
    g_app.preferences.speak_messages=client_speak_messages_selected;
    check(message(4006,36,21)&&speech_count==2&&message(4007,37,20)&&speech_count==3,
          "speech: Only for currently selected channel reads that channel only");
    // A 230-character message of 10-character words: the line ("Peer said " plus the text) stops at 200 characters,
    // then at the space before them.
    char words[400]; u32 used=0;
    words[used++]='"';
    for(u32 i=0;i<23;++i) { copy_bytes(words+used,"abcdefghi ",10); used+=10; }
    words[used++]='"';
    check(message(4011,41,20,utf8_literal("\"look ||the end|| at https://www.example.com/a?b=1 now\""))&&
              speech_count==4&&last(utf8_literal("Peer said look Spoiler at example.com now"))&&
              message(4012,42,20,{words,used})&&speech_count==5&&spoken_bytes==199&&spoken[198]=='i',
          "speech: as Discord, a spoiler is read as \"Spoiler\", a link as its domain, and the line stops by 200 "
          "characters at a space");
    // A reply, as Discord reads it: the replied-to author by their server nickname, else by their name.
    constexpr auto reply=utf8_literal(R"(,"message_reference":{"message_id":"3990","channel_id":"20"},"referenced_message":{"id":"3990","channel_id":"20","author":{"id":"7","username":"other","global_name":"Ola"},"content":"x","timestamp":"2026-10-02T00:00:00Z","type":0})");
    check(message(4013,43,20,utf8_literal("\"sure\""),2,reply,utf8_literal("Peer"),0,19)&&speech_count==6&&
              last(utf8_literal("Peer replied to Ola sure")),
          "speech: a reply is read as \"{name} replied to {name} {text}\" with the replied-to author's name");
    static GuildMemberRecord reply_members[2];
    static u32 reply_order[2];
    check(guild_member_store_initialize(&f.ui.guild_member_store,{reply_members,2},{reply_order,2})&&
              guild_member_store_upsert(&f.ui.guild_member_store,f.ui.chat_state,10,7,utf8_literal("Oli"),{},false,
                                        GuildMemberStatus::online).ok()&&
              message(4014,44,20,utf8_literal("\"again\""),2,reply,utf8_literal("Peer"),0,19)&&speech_count==7&&
              last(utf8_literal("Peer replied to Oli again")),
          "speech: a reply names the replied-to author by their server nickname");
    reset_value(&f.ui.guild_member_store);
    // Each later message has a newer sequence than the replies: an older one never reaches the speech checks.
    deafened=true;
    check(message(4008,45,20)&&speech_count==7,"speech: nothing is read while deafened");
    deafened=false;
    f.relationship_flags=notification_gate_blocked;
    check(message(4009,46,20)&&speech_count==7,"speech: a blocked user's messages are never read");
    f.relationship_flags=0;
    check(settings(utf8_literal(R"({"guild_id":"10","channel_overrides":[{"channel_id":"20","muted":true}]})"))&&
              message(4010,47,20)&&speech_count==7,
          "speech: a muted channel is never read");
    g_app.preferences.speak_messages=client_speak_messages_never;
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
    const auto* other = chat_state_store_find_channel(f.ui.chat_state, 21);
    check(other && other->last_message_id == 500 && message(400, 13) && f.delivered == 2 &&
        other->last_message_id == 500 && f.last.target.message_id == 400,
        "notification application: older admitted live create is observed even when latest-message counter stays unchanged");
    check(message(400, 14) && f.delivered == 2 && message(401, 13) && f.delivered == 2,
        "notification application: message identity and nonincreasing sequence both suppress duplicate delivery");
    check(lifecycle(GatewayClientEventKind::reconnecting) && message(402, 15) && f.delivered == 2 &&
        lifecycle(GatewayClientEventKind::resumed) && message(500, 16) && f.delivered == 2 &&
        message(403, 17) && f.delivered == 3,
        "notification application: reconnect suppresses; RESUMED retains identity suppression and admits fresh creates");

    f.relationship_flags = notification_gate_blocked;
    check(message(510, 18) && f.delivered == 3, "notification application: blocked relationship suppresses independently");
    f.relationship_flags = notification_gate_ignored;
    check(message(511, 19) && f.delivered == 3, "notification application: ignored relationship suppresses independently");
    f.relationship_flags = 0; f.relationship_known = false;
    check(message(512, 20) && f.delivered == 3, "notification application: unknown relationship authority fails closed");
    f.relationship_known = true;
    check(dispatch(utf8_literal("CHANNEL_UPDATE"), utf8_literal(R"({"id":"21","guild_id":"10","type":0,"permission_overwrites":[{"id":"10","type":0,"allow":"0","deny":"1024"}]})")) &&
        message(513, 21) && f.delivered == 3,
        "notification application: actual channel permission mutation suppresses inaccessible creates");
    check(dispatch(utf8_literal("CHANNEL_UPDATE"), utf8_literal(R"({"id":"21","guild_id":"10","type":0,"permission_overwrites":[]})")) &&
        message(514, 22) && f.delivered == 4, "notification application: restored view permission admits subsequent live create");
    check(message(516, 24, 21, utf8_literal("\"hello\""), 1) && f.delivered == 4 &&
        message(517, 25, 21, utf8_literal("\"hello\""), 2, utf8_literal(",\"flags\":4096")) && f.delivered == 4,
        "notification application: self authored and suppress-notifications creates do not emit");
    check(message(518, 26, 21, utf8_literal("\"hello\""), 2, {}, utf8_literal("Peer"), 1048576) && f.delivered == 4,
        "notification application: actual author policy metadata suppresses known spammer");

    check(message(520, 27, 21, utf8_literal("\"before ||private secret|| after\"")) && f.delivered == 5 &&
        body(utf8_literal("before [Spoiler] after")), "notification application: preview redacts spoiler bytes through production markdown");
    check(message(521, 28, 21, utf8_literal("\"\"")) && f.delivered == 6 && body(utf8_literal("New message")),
        "notification application: empty content has generic preview");
    check(message(522, 29, 21, utf8_literal("\"prefix\\u0000private\"")) && f.delivered == 7 && safe_text() &&
        (f.last.body_bytes == 0 || body(utf8_literal("New message"))),
        "notification application: embedded NUL cannot leak a truncated raw content suffix");
    check(message(523, 30, 21, utf8_literal("\"hello\""), 2, {}, utf8_literal("Peer\\u0000private")) &&
        f.delivered == 8 && safe_text() && f.last.title_bytes == 0,
        "notification application: embedded author NUL cannot become a truncated private title");
    char oversized[780]; oversized[0] = '"';
    for (u32 i = 1; i < sizeof(oversized) - 1; ++i) oversized[i] = 's';
    oversized[sizeof(oversized) - 1] = '"';
    check(message(524, 31, 21, {oversized, sizeof(oversized)}) && f.delivered == 9 && body(utf8_literal("New message")),
        "notification application: oversize preview uses generic label rather than raw source prefix");

    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgcKBQoDZG5k"}})")) &&
        message(530, 32) && f.delivered == 9, "notification application: actual partial DND protobuf update suppresses");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":""}})")) &&
        message(531, 33) && f.delivered == 9, "notification application: sparse empty partial proto preserves existing DND");
    check(global(utf8_literal(R"({"partial":false,"settings":{"type":1,"proto":""}})")) &&
        message(532, 34) && f.delivered == 10, "notification application: full global replacement clears old DND to connected defaults");
    check(settings(utf8_literal(R"({"guild_id":"10","version":11,"muted":true})")) &&
        message(540, 35) && f.delivered == 10 && settings(utf8_literal(R"({"guild_id":"10","version":12})")) &&
        message(541, 36) && f.delivered == 10,
        "notification application: sparse settings merge keeps explicit mute while full entry replaces overrides");
    check(settings(utf8_literal(R"({"guild_id":"10","version":13,"muted":false})")) &&
        message(542, 37) && f.delivered == 11, "notification application: explicit unmute resumes eligibility");
    check(settings_store().override_count == 0,
        "notification application: full guild update replaces prior channel override set");

    check(dispatch(utf8_literal("THREAD_CREATE"), utf8_literal(R"({"id":"30","guild_id":"10","parent_id":"21","type":11,"name":"joined","thread_metadata":{"archived":false},"member":{"id":"30","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":2}})")) &&
        settings_store().thread_count == 1 && message(550, 38, 30) && f.delivered == 12,
        "notification application: real thread channel sidecar hydrates self membership outside selected participant cache");
    check(dispatch(utf8_literal("THREAD_MEMBER_UPDATE"), utf8_literal(R"({"id":"30","guild_id":"10","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":8})")) &&
        message(551, 39, 30) && f.delivered == 12,
        "notification application: live self thread NONE flags suppress without touching selected timeline");
    check(dispatch(utf8_literal("THREAD_MEMBER_UPDATE"), utf8_literal(R"({"id":"30","guild_id":"10","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":2})")) &&
        message(552, 40, 30) && f.delivered == 13,
        "notification application: full self thread update restores ALL and unmuted defaults");
    check(dispatch(utf8_literal("CHANNEL_DELETE"), utf8_literal(R"({"id":"30","guild_id":"10","type":11})")) &&
        settings_store().thread_count == 0,
        "notification application: channel deletion clears notification membership alongside ordinary state");

    check(dispatch(utf8_literal("USER_UPDATE"), utf8_literal(R"({"id":"1","restricted_schedule":{"rules":[{"enabled":true}]}})")) &&
        message(560, 41) && f.delivered == 13,
        "notification application: enabled unknown restriction invalidates earlier READY known-clear authority");
    check(dispatch(utf8_literal("USER_UPDATE"), utf8_literal(R"({"id":"1","restricted_schedule":{"rules":[]}})")) &&
        message(561, 42) && f.delivered == 14,
        "notification application: proven empty restriction rules restore explicit clear authority");

    const u32 before_reset = f.delivered;
    check(hydrate(ready, 1) && message(500, 2) && f.delivered == before_reset + 1,
        "notification application: fresh READY resets version and old sequence/message identities");
    check(settings(utf8_literal(R"({"guild_id":"10","version":11,"message_notifications":2})")) &&
        message(570, 3) && f.delivered == before_reset + 1,
        "notification application: post-READY settings NONE suppresses live create");
    // A new authoritative READY admits its lower version instead of treating
    // its defaults as a stale partial mutation from the previous session.
    check(hydrate(ready, 1) && message(570, 2) && f.delivered == before_reset + 2,
        "notification application: lower-version fresh session replaces prior NONE policy");
    const u32 before_partial = f.delivered;
    check(snapshot(utf8_literal(R"({"entries":[{"guild_id":"99","message_notifications":2}],"partial":true,"version":20})")),
        "notification application: actual partial snapshot producer admission succeeds");
    check(settings_store().guild_count == 2 && settings_store().override_count == 1,
        "notification application: partial snapshot preserves omitted guild and override counts");
    check(message(571, 3) && f.delivered == before_partial + 1,
        "notification application: partial snapshot preserves omitted guild live eligibility");
    check(snapshot(utf8_literal(R"({"entries":[],"partial":false,"version":1})")),
        "notification application: actual full snapshot producer admission succeeds");
    check(settings_store().guild_count == 0 && settings_store().override_count == 0,
        "notification application: full snapshot replaces prior guild and override counts");
    check(message(572, 4) && f.delivered == before_partial + 2,
        "notification application: full snapshot reset version retains live default eligibility");
    const u32 before_metadata = f.delivered;
    check(dispatch(utf8_literal("GUILD_UPDATE"), utf8_literal(R"({"id":"10","name":"Guild","owner_id":"99","roles":[{"id":"10","name":"@everyone","permissions":"68608"}],"lurking":true})")) &&
        message(580, 5) && f.delivered == before_metadata &&
        dispatch(utf8_literal("GUILD_UPDATE"), utf8_literal(R"({"id":"10","name":"Guild","owner_id":"99","roles":[{"id":"10","name":"@everyone","permissions":"68608"}],"lurking":false})")) &&
        message(581, 6) && f.delivered == before_metadata + 1,
        "notification application: actual guild metadata toggles lurking gate without unrelated state reset");
    const u32 before_partial_ready=f.delivered;
    check(hydrate(ready,1) && message(590,2) && f.delivered==before_partial_ready+1,
        "notification application: full READY restores the initial guild policy");
    check(hydrate(ready,1,false,utf8_literal(R"({"entries":[{"guild_id":"99","message_notifications":2}],"partial":true,"version":20})")),
        "notification application: same-account partial READY producer succeeds");
    check(settings_store().guild_count==2 && settings_store().override_count==1 && message(591,2) &&
        f.delivered==before_partial_ready+2,
        "notification application: same-account partial READY retains omitted settings and resets numeric create sequence");
    const u32 before_snapshot_versions=f.delivered;
    check(snapshot(utf8_literal(R"({"entries":[{"guild_id":"99","version":100,"message_notifications":0},{"guild_id":"10","version":4,"message_notifications":2}],"partial":false,"version":100})")),
        "notification application: full snapshot admits descending per-entry versions");
    check(settings_store().guild_count==2 && !settings_store().override_count && message(600,3) &&
        f.delivered==before_snapshot_versions,
        "notification application: lower-version full snapshot entry retains explicit NONE rather than implicit ALL");
    check(snapshot(utf8_literal(R"({"entries":[{"guild_id":"99","version":200,"message_notifications":2},{"guild_id":"10","version":5,"message_notifications":0}],"partial":true,"version":200})")),
        "notification application: partial snapshot admits descending per-entry versions");
    check(message(601,4) && f.delivered==before_snapshot_versions+1,
        "notification application: lower-version partial snapshot entry restores explicit ALL");
    check(settings(utf8_literal(R"({"guild_id":"10","version":150,"message_notifications":2})")) &&
        message(602,5) && f.delivered==before_snapshot_versions+2,
        "notification application: snapshot admission preserves maximum version for later stale live update guard");

    GatewayClientEvent barrier{};barrier.kind=GatewayClientEventKind::dispatch;
    barrier.dispatch_kind=GatewayClientDispatchKind::notification_snapshot_begin;
    barrier.notification.flags=gateway_notification_partial|gateway_notification_version_known;
    barrier.notification.version=201;
    const u32 before_barrier=f.delivered;
    check(publish(nullptr,barrier,{}) && message(603,6) && f.delivered==before_barrier,
        "notification application: open typed policy snapshot blocks interleaved live create admission");
    barrier.dispatch_kind=GatewayClientDispatchKind::notification_snapshot_complete;
    check(publish(nullptr,barrier,{}) && message(604,7) && f.delivered==before_barrier+1,
        "notification application: successful policy completion restores previously armed eligibility without rearming READY");
    const u32 before_incomplete=f.delivered;
    check(snapshot(utf8_literal(R"({"entries":[{"guild_id":"10","message_notifications":99}],"partial":true,"version":202})")) &&
        message(605,8) && f.delivered==before_incomplete,
        "notification application: malformed snapshot remains typed incomplete and blocks prior known eligibility");
    check(snapshot(utf8_literal(R"({"entries":[],"partial":false,"version":203})")) &&
        message(606,9) && f.delivered==before_incomplete+1,
        "notification application: successful full policy snapshot recovers incomplete barrier on already armed session");

    const u32 before_empty_status=f.delivered;
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgcKBQoDZG5k"}})")) &&
        message(607,10) && f.delivered==before_empty_status,
        "notification application: known DND establishes full empty-wrapper regression precondition");
    // root status(11), status StringValue(1), explicitly present empty wrapper.
    check(global(utf8_literal(R"({"partial":false,"settings":{"type":1,"proto":"WgIKAA=="}})")) &&
        message(608,11) && f.delivered==before_empty_status+1,
        "notification application: full present empty status wrapper resolves effective connected ONLINE");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgcKBQoDZG5k"}})")) &&
        message(609,12) && f.delivered==before_empty_status+1,
        "notification application: known DND establishes partial empty-wrapper regression precondition");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgIKAA=="}})")) &&
        message(610,13) && f.delivered==before_empty_status+2,
        "notification application: partial present empty status wrapper replaces DND with effective connected ONLINE");
    check(global(utf8_literal(R"({"partial":false,"settings":{"type":1,"proto":"AB=="}})")) &&
        message(611,14) && f.delivered==before_empty_status+2,
        "notification application: malformed entire proto stays unknown rather than receiving valid-wrapper defaults");
    check(global(utf8_literal(R"({"partial":false,"settings":{"type":1,"proto":"WgIKAA=="}})")) &&
        message(612,15) && f.delivered==before_empty_status+3,
        "notification application: valid full empty wrapper recovers unknown entire proto authority");
    const u32 before_group_replacement=f.delivered;
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"OgQqAggB"}})")) &&
        message(613,16) && f.delivered==before_group_replacement,
        "notification application: present notifications group enables indefinite quiet mode");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgA="}})")) &&
        message(614,17) && f.delivered==before_group_replacement,
        "notification application: empty partial status group preserves unrelated quiet group");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"OgA="}})")) &&
        message(615,18) && f.delivered==before_group_replacement+1,
        "notification application: empty partial notifications group clears quiet and expiry defaults");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WhAKBQoDZG5kIQEAAAAAAAAA"}})")) &&
        message(616,19) && f.delivered==before_group_replacement+2,
        "notification application: expired finite DND projects connected ONLINE before admission");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgcKBQoDZG5k"}})")) &&
        message(617,20) && f.delivered==before_group_replacement+2,
        "notification application: replacement status group clears omitted old expiry so new DND remains indefinite");
    check(global(utf8_literal(R"({"partial":true,"settings":{"type":1,"proto":"WgA="}})")) &&
        message(618,21) && f.delivered==before_group_replacement+3,
        "notification application: empty partial status group clears DND to effective connected ONLINE");
    // Hold the actual production continuation while admitted creates reuse the
    // producer payload and stack preview. Storage must retain copied FIFO text.
    check(hydrate(ready,1),"notification application: fresh READY prepares bounded burst");
    f.auto_drain=false;
    const u32 before_burst=f.delivered;
    bool admitted=true;
    for(u32 i=0;i<32;++i) admitted=admitted && application_notifications_can_pop(&g_app) &&
        message(700+i,2+i,21,i?utf8_literal("\"later\""):utf8_literal("\"first copied body\""));
    check(admitted && f.delivered==before_burst &&
        !application_notifications_can_pop(&g_app) && application_notifications_gateway_pending(&g_app),
        "notification application: copied burst fills exactly32 rows and pre-pop admission applies backpressure");
    application_notifications_drain(&g_app);
    check(f.delivered==before_burst+1 && f.last.target.message_id==700 && body(utf8_literal("first copied body")) &&
        application_notifications_can_pop(&g_app) && !application_notifications_gateway_pending(&g_app),
        "notification application: one outer continuation submits one copied FIFO intent and releases producer capacity");
    application_notifications_ack(&g_app,21);
    for(u32 i=0;i<31;++i) application_notifications_drain(&g_app);
    check(f.delivered==before_burst+1,"notification application: ACK purges all pending channel intents before submission");
    check(message(750,40) && hydrate(ready,1) && drain_shows_nothing(),
        "notification application: READY discards prior-generation copied intents");
    check(message(751,2),"notification application: copied intent prepares current permission revalidation");
    auto* queued_channel=const_cast<ChannelRecord*>(chat_state_store_find_channel(f.ui.chat_state,21));
    if(queued_channel) queued_channel->actions&=~channel_action_view;
    application_notifications_drain(&g_app);
    if(queued_channel) queued_channel->actions|=channel_action_view;
    check(queued_channel && f.delivered==before_burst+1 && drain_shows_nothing(),
        "notification application: lost current view permission retires copied intent without delivery");
    check(hydrate(ready,1) && message(752,2),"notification application: copied intent prepares device toggle revalidation");
    g_app.preferences.desktop_enabled=false;
    application_notifications_drain(&g_app);
    g_app.preferences.desktop_enabled=true;
    check(f.delivered==before_burst+1 && drain_shows_nothing(),
        "notification application: disabled device popup sink retires copied intent without delivery");
    const bool deleted=hydrate(ready,1) && message(790,2) && message(791,3) &&
        dispatch(utf8_literal("MESSAGE_DELETE"),utf8_literal(R"({"id":"790","channel_id":"21"})")) &&
        message(792,4) && message(793,5) &&
        dispatch(utf8_literal("MESSAGE_DELETE_BULK"),utf8_literal(R"({"ids":["792","793"],"channel_id":"21"})"));
    application_notifications_drain(&g_app);
    check(deleted && f.delivered==before_burst+2 && f.last.target.message_id==791 && drain_shows_nothing(),
        "notification application: single and bulk deletion purge matching copied intents and keep the other FIFO message");
    check(message(794,6),"notification application: copied intent prepares required action revalidation");
    g_app.account.status.required_action=AccountRequirement::agreements;
    application_notifications_drain(&g_app);
    g_app.account.status.required_action=AccountRequirement::none;
    check(f.delivered==before_burst+2 && drain_shows_nothing(),
        "notification application: current required action blocks a previously admitted copied intent");
    f.auto_drain=true;
    check(settings(utf8_literal(R"({"guild_id":"10","muted":true})")) &&
        dispatch(utf8_literal("THREAD_CREATE"),utf8_literal(R"({"id":"31","guild_id":"10","parent_id":"21","type":11,"name":"joined","thread_metadata":{"archived":false},"member":{"id":"31","user_id":"1","join_timestamp":"2026-10-01T00:00:00Z","flags":2}})")),
        "notification application: guild settings and self thread membership precede unavailable transition");
    check(dispatch(utf8_literal("GUILD_DELETE"),utf8_literal(R"({"id":"10","unavailable":true})")),
        "notification application: unavailable guild preserves ordinary state admission");
    check(settings_store().guild_count==1 && settings_store().thread_count==0,
        "notification application: unavailable retains notification choices while clearing self thread membership");
    check(dispatch(utf8_literal("GUILD_DELETE"),utf8_literal(R"({"id":"10","unavailable":false})")) &&
        !settings_store().guild_count,
        "notification application: actual leave frees guild notification authority");
    application_notifications_account_stop(&g_app);
    check(!settings_store().guild_count && !settings_store().override_count && !settings_store().thread_count &&
        f.navigation_calls == 0 && message(800, 50) && f.delivered == before_burst+2,
        "notification application: account stop discards owner authority and never navigates");
    application_notifications_release(&g_app);
    dm_regressions(check);
    speech_regressions(check);
    sound_regressions(check);
    voice_sound_regressions(check);
    controls_regressions(check);
    retention_regressions(check);
    check(initialize()&&hydrate(),"read badge host: production settings and relationship owner initialize");
    const auto badge_channel=[&]() noexcept {return chat_state_store_find_channel(f.ui.chat_state,21);};
    g_app.preferences.desktop_enabled=false;g_app.preferences.message_sounds_enabled=false;
    check(message(3000,11)&&badge_channel()->mention_count==0&&
        dispatch(utf8_literal("NOTIFICATION_SETTINGS_UPDATE"),utf8_literal(R"({"flags":32})"),12)&&
        message(3001,13)&&badge_channel()->mention_count==1&&(badge_channel()->read_flags&4u),
        "read badge host: account flag sidecar enables low-importance all-message counts independently of output preferences");
    f.relationship_flags=notification_gate_blocked;
    check(message(3002,14)&&badge_channel()->mention_count==1,
        "read badge host: production relationship authority blocks all-message counts");
    f.relationship_flags=notification_gate_ignored;
    check(message(3003,15)&&badge_channel()->mention_count==1,
        "read badge host: ignored relationship cannot increment all-message counts");
    f.relationship_flags=0;
    check(settings(utf8_literal(R"({"guild_id":"10","muted":true})"))&&
        message(3004,21)&&badge_channel()->mention_count==1,
        "read badge host: inherited guild mute blocks non-ping badges");
    check(dispatch(utf8_literal("MESSAGE_CREATE"),utf8_literal(R"({"id":"3005","channel_id":"21","type":0,"author":{"id":"2","username":"Peer"},"content":"","timestamp":"2026-10-02T00:00:00Z","mention_everyone":false,"mentions":[{"id":"1","username":"self"}],"mention_roles":[]})"),22)&&
        badge_channel()->mention_count==2&&!(badge_channel()->read_flags&4u),
        "read badge host: direct guild mention survives mute and upgrades low-importance count");
    const u64 badge_cursor=badge_channel()->last_read_message_id;
    check(message(3006,23,21,utf8_literal("\"\""),1,{},utf8_literal("self"),0,46)&&
        badge_channel()->last_read_message_id==badge_cursor&&badge_channel()->mention_count==2,
        "read badge host: own poll result does not clear existing read cursor or counts");
    check(dispatch(utf8_literal("NOTIFICATION_SETTINGS_UPDATE"),utf8_literal(R"({"flags":0})"),24)&&
        settings(utf8_literal(R"({"guild_id":"10","muted":false})"))&&
        message(3007,25)&&badge_channel()->mention_count==2,
        "read badge host: account flag update disables all-message counts without discarding existing pings");
    application_notifications_release(&g_app);
}
} // namespace maicord

namespace maicord::app_detail {
void application_taskbar_attention_notify() noexcept {
    ++notification_application_probe::taskbar_flashes;
}
bool application_friends_notification_gates(u64, u32* gates) noexcept {
    if (!gates || !notification_application_probe::fixture.relationship_known) return false;
    *gates = notification_application_probe::fixture.relationship_flags;
    return true;
}
bool application_navigate_known_message(u64, u64) noexcept {
    ++notification_application_probe::fixture.navigation_calls;
    return false;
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
    if (state == DesktopNotificationShowState::submitted)
        return {state, {}, true};
    return {state, {DesktopNotificationError::transport, 1}, true};
}
DesktopNotificationResult desktop_notifications_remove_message(DesktopNotifications*,
                                                               DesktopNotificationActivation target) noexcept {
    if (fixture.removal_count < 64)
        fixture.removals[fixture.removal_count] = target;
    ++fixture.removal_count;
    return fixture.removal_result;
}
DesktopNotificationResult desktop_notifications_remove_channel(DesktopNotifications*, u64, u64 channel) noexcept {
    ++fixture.channel_removals;
    fixture.channel_removed = channel;
    return {};
}
DesktopNotificationResult desktop_notifications_history_step(DesktopNotifications*, bool* pending) noexcept {
    *pending = false;
    return {};
}
bool desktop_notifications_history_pending(const DesktopNotifications*) noexcept { return false; }
DesktopNotificationResult desktop_notifications_remove_profile(DesktopNotifications*, u64) noexcept { return {}; }
DesktopNotificationResult desktop_notifications_setting(DesktopNotifications*, u32* setting) noexcept {
    *setting = 0;
    return {};
}
DesktopNotificationResult desktop_notifications_set_wake(DesktopNotifications*, const Waker&) noexcept { return {}; }
bool desktop_notifications_take_activation(DesktopNotifications*, DesktopNotificationActivation*) noexcept { return false; }
void desktop_notifications_discard_activations(DesktopNotifications*) noexcept {}
void desktop_notifications_release(DesktopNotifications*) noexcept {}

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
    if (!fixture.sound_result.ok())
        return fixture.sound_result;
    if (fixture.sound_count >= 64)
        return {NotificationAudioError::full_queue, 0};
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

// The clock and page calls of the owner (notifications_fixture.hpp).
namespace maicord::notification_fixture {
u64 now() noexcept {
    return fixture.sound_now;
}
void* pages(usize bytes, u32 kind) noexcept {
    auto& f = fixture;
    const bool index = kind == 2 && f.index_next;
    if (kind == 2)
        f.index_next = false;
    if ((kind == 1 && f.refuse_pages == 1) || (index && f.refuse_pages == 2))
        return nullptr;
    void* block = pages_allocate(bytes);
    if (block && kind == 1) {
        f.index_next = true;
        ++f.row_banks;
        f.row_capacity = static_cast<u32>(bytes / sizeof(NotificationRetentionRow));
    }
    if (block && (kind == 1 || index) && f.bank_count < 8)
        f.banks[f.bank_count++] = block;
    return block;
}
bool release(void* base) noexcept {
    auto& f = fixture;
    for (u32 i = 0; i < f.bank_count; ++i)
        if (f.banks[i] == base) {
            f.banks[i] = f.banks[--f.bank_count];
            break;
        }
    return pages_release_call(base) != 0;
}
} // namespace maicord::notification_fixture

namespace maicord {
namespace application_notifications_entry {
u32 failures;
void check(bool passed, const char* message) noexcept {
    test_check(&failures, passed, message);
}
}
}
extern "C" __declspec(noreturn) void WINAPI maicord_application_notifications_tests_entry() noexcept {
    maicord::test_application_notifications(maicord::application_notifications_entry::check);
    maicord::test_process_exit(maicord::application_notifications_entry::failures ? 1 : 0);
}
