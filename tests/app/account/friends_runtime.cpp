#include "account/user_actions.hpp"
#include "../../../src/app/account/friends.cpp"
#include "../../../src/model/chat/edit_history_state.hpp"
#include "shell/state.hpp"
#include "../../support/account_module_fake.hpp"
#include "account/friends.hpp"
#include "chat/application_private_conversation.hpp"
#include "account/profile.hpp"
#include "chat/messages/interaction.hpp"
#include "chat/composer/text_form.hpp"
#include "account/friends_search.hpp"
#include "account/friends_storage.hpp"
#include "plugins/plugins.hpp"
#include "maicord/app/account/account_relationships.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/utf.hpp"
#include "../../support/presence_activities.hpp"
#include "maicord/platform/window/clipboard.hpp"
#include "../../support/application_action_captcha_stubs.hpp"
#include "../../support/test_output.hpp"

#include "maicord/platform/window/key.hpp"
#include "../../support/window_fixture.hpp"
#include "../../support/test_user_bank.hpp"

namespace maicord::friends_runtime_test {
using namespace app_detail;
struct AccountFixture { RestClient rest; } account{};
UiWidget popup_widgets[32]{};UiLayoutNode popup_nodes[32]{};u8 modal_token{};
TestUserBank<64, 8192> user_bank;
struct Observations {
    u32 failures, submissions, builds, form_opens, input_layouts, input_syncs;
    u64 request_id, user_id, profile_user, dm_user, call_channel;
    RelationshipOperation operation;
    RestMethod method;
    RestClientSubmitError admission;
    bool settings, fail_build;
    char body[256]; u32 body_bytes;
    char target[128];u32 target_bytes;
    char headers[128];u32 header_bytes; // the request's extra header lines (X-Context-Properties)
    u32 response_capacity; // of the last large-response submission
    char clipboard[kFriendsSearchBytes];u32 clipboard_bytes;
    ApplicationTextFormRequest form;
} seen{};
void check(bool valid, const char* label) noexcept { test_check(&seen.failures, valid, label); }
// The X-Context-Properties line of {"location":"Friends"}.
constexpr auto kFriendsContext = utf8_literal("X-Context-Properties: eyJsb2NhdGlvbiI6IkZyaWVuZHMifQ==\r\n");
bool context_is(Utf8View expected) noexcept {
    return utf8_equal({seen.headers, seen.header_bytes}, expected);
}
bool synthetic_input(UiInputKind kind, u32 code, bool repeated, bool control = false) noexcept {
    null_window_release_keys();
    if (control) window_test::hold(key::ctrl);
    const bool handled = application_friends_input(kind, code, repeated);
    null_window_release_keys();
    return handled;
}
UiFriendsScene* scene() noexcept { return const_cast<UiFriendsScene*>(application_friends_requests_active()?
    g_app.renderer.friends_requests_scene:g_app.renderer.friends_scene); }
bool publish(void*, const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    application_friends_gateway(event, payload); return true;
}
bool snapshot(Utf8View json, u64 sequence, Utf8View presences = {}) noexcept {
    u32 array_scratch[4096]{}, object_scratch[1024]{};
    static char payload[kGatewayClientDispatchPayloadCapacity];
    return gateway_client_publish_relationship_snapshot({json, 0, JsonValueKind::array},
        presences.bytes ? JsonValue{presences, 0, JsonValueKind::object} : JsonValue{},
        {array_scratch, 4096}, {object_scratch, 1024}, {payload, kGatewayClientDispatchPayloadCapacity}, sequence,
        1000, publish, nullptr).ok();
}
bool relationship_event(Utf8View name, GatewayClientDispatchKind kind, Utf8View json, u64 sequence,
                        bool synchronize) noexcept {
    u32 scratch[1024]{};char storage[512]{};
    GatewayEnvelope envelope{};
    envelope.event_name = {name, 0, false};
    envelope.data = {json, 0, JsonValueKind::object};
    envelope.has_event_name = true;envelope.has_sequence = true;envelope.sequence = sequence;
    GatewayClientEvent event{};ConstSlice<u8> payload{};
    const auto routed = gateway_client_route_dispatch(envelope, {scratch, 1024}, 64, {storage, 512}, {}, 4, &event, &payload);
    if (!routed.ok() || event.dispatch_kind != kind) return false;
    application_friends_gateway(event, payload);
    return !synchronize || application_friends_synchronize();
}
bool remove_relationship(Utf8View json, u64 sequence, bool synchronize = true) noexcept {
    return relationship_event(utf8_literal("RELATIONSHIP_REMOVE"), GatewayClientDispatchKind::relationship_remove, json,
                              sequence, synchronize);
}
bool add_relationship(Utf8View json, u64 sequence) noexcept {
    return relationship_event(utf8_literal("RELATIONSHIP_ADD"), GatewayClientDispatchKind::relationship_add, json, sequence,
                              true);
}
bool action(UiFriendsAction operation, u64 user = 0, UiFriendsTab tab = UiFriendsTab::all,UiFriendsSectionKind section=UiFriendsSectionKind::incoming) noexcept {
    auto* current = scene();
    // Tab leaves the fields (Add Friend's username, then its note).
    for(u32 field=0;field<3&&application_friends_search_focused();++field){
        synthetic_input(UiInputKind::key_down,key::tab,false);
        synthetic_input(UiInputKind::key_up,key::tab,false);
    }
    if(operation==UiFriendsAction::profile||operation==UiFriendsAction::remove||operation==UiFriendsAction::block||
        operation==UiFriendsAction::ignore||operation==UiFriendsAction::unignore||operation==UiFriendsAction::nickname||
        operation==UiFriendsAction::voice_call){
        if(!current||!action(UiFriendsAction::more,user,tab)||!g_app.popup_scene.active||g_app.popup_scene.owner_id!=user)return false;
        return application_friends_popup_action(0xF100u+static_cast<u32>(operation));
    }
    if (!current || !ui_friends_scene_focus(current, {operation, user, tab,section})) return false;
    g_app.context_focus = &current->widgets;
    const bool down = synthetic_input(UiInputKind::key_down, key::enter, false);
    const bool up = synthetic_input(UiInputKind::key_up, key::enter, false);
    return down && up;
}
bool save_form(Utf8View text={}) noexcept {
    const auto form=seen.form;
    if(!form.valid||!form.save||!form.valid(form.owner)||!form.save(form.owner,text))return false;
    g_app.text_form=nullptr;return true;
}
void cancel_form() noexcept {g_app.text_form=nullptr;}
bool replace_query(Utf8View query) noexcept {
    const auto target=application_friends_search_target();u32 length=0,units=0,written=0,next=0;u16 input[128]{};TextInputChange change{};
    if(!text_input_ready(target)||text_input_length(target,&length)==TextInputResult::invalid_input||
        !utf8_utf16_position_for_byte_offset(query,query.bytes,&units)||
        !utf8_copy_utf16_range(query,0,units,{input,128},&written,&next)||next!=units)return false;
    const auto result=text_input_replace(target,0,length,{input,written},&change);
    return (result==TextInputResult::changed||result==TextInputResult::unchanged)&&application_friends_search_changed(result==TextInputResult::changed);
}
bool tab(UiFriendsTab value) noexcept { return action(UiFriendsAction::select_tab, 0, value); }
bool row(u64 id, UiFriendsRow* output) noexcept {
    const auto* current = scene();
    if (!current || !current->source || !current->source->find || !current->source->resolve) return false;
    u32 index = 0;
    return current->source->find(current->source->context, id, &index) &&
        current->source->resolve(current->source->context, index, output);
}
bool response(u64 id, u16 status, Utf8View body = {}, u64 retry_at = 0, ApiRejection rejection = {}) noexcept {
    RestClientResponse completed{};
    completed.request_id = id;completed.status_code = status;completed.retry_at_ms = retry_at;
    completed.body_bytes = body.bytes;completed.rejection = rejection;
    return application_friends_response(completed, body);
}
bool recovery_error(u64 sequence) noexcept {
    GatewayClientEvent event{};
    event.kind = GatewayClientEventKind::dispatch;event.sequence = sequence;
    event.dispatch_kind = GatewayClientDispatchKind::relationship_snapshot_begin;
    application_friends_gateway(event, {});
    event.dispatch_kind = GatewayClientDispatchKind::relationship_snapshot_complete;
    event.state.record_count = 1; // Declares a missing item: keep the old active model.
    application_friends_gateway(event, {});
    return application_friends_synchronize() && scene() && scene()->phase == UiFriendsPhase::error;
}
RestClientSubmitResult WINAPI submit(void* instance, RelationshipOperation operation,
    u64 user, Utf8View username, u64 id, RelationshipLocation location) noexcept {
    if (instance != &account) return {RestClientSubmitError::invalid_input};
    seen.operation = operation;seen.user_id = user;
    return account_relationship_submit(&account.rest, operation, user, username, id, location);
}
void confirmation_runtime_fixture() noexcept {
    constexpr auto strangers=utf8_literal(R"([{"id":"61","type":3,"is_stranger_request":true,"user":{"id":"61","username":"stranger"}},{"id":"80","type":3,"user":{"id":"80","username":"unknown"}},{"id":"70","type":1,"user":{"id":"70","username":"friend"}}])");
    check(snapshot(strangers,200)&&application_friends_synchronize()&&tab(UiFriendsTab::pending),"friends confirmation: publishes stranger and ordinary incoming requests");
    auto submitted=seen.submissions,opened=seen.form_opens;
    check(action(UiFriendsAction::accept,61,UiFriendsTab::pending)&&seen.form_opens==opened+1&&seen.form.confirmation_only&&
        seen.form.valid(seen.form.owner)&&seen.submissions==submitted&&!application_friends_pending(4000),
        "friends confirmation: known stranger requires native approval before any PUT admission");
    const auto approved=seen.form;
    check(save_form()&&approved.valid(approved.owner)&&!approved.save(approved.owner,{})&&application_friends_submit(201,4000)&&
        seen.operation==RelationshipOperation::accept_stranger&&seen.user_id==61&&
        utf8_equal({seen.body,seen.body_bytes},utf8_literal("{\"confirm_stranger_request\":true}"))&&response(201,204),
        "friends confirmation: one explicit approval queues exact stranger consent body and rejects duplicate Save while busy");
    submitted=seen.submissions;opened=seen.form_opens;
    check(action(UiFriendsAction::accept,80,UiFriendsTab::pending)&&application_friends_submit(202,4100)&&
        seen.operation==RelationshipOperation::accept&&utf8_equal({seen.body,seen.body_bytes},utf8_literal("{}"))&&
        response(202,400,{},0,{80013,false,false})&&seen.form_opens==opened+1&&seen.form.confirmation_only&&
        seen.submissions==submitted+1&&!application_friends_pending(100000)&&!application_friends_next_wake(),
        "friends confirmation: server 80013 opens approval without silent consent or automatic PUT retry");
    check(save_form()&&application_friends_submit(203,4200)&&seen.operation==RelationshipOperation::accept_stranger&&
        utf8_equal({seen.body,seen.body_bytes},utf8_literal("{\"confirm_stranger_request\":true}"))&&response(203,204)&&tab(UiFriendsTab::all),
        "friends confirmation: server-requested approval sends consent only after native Save");
    submitted=seen.submissions;opened=seen.form_opens;
    check(action(UiFriendsAction::more,70)&&g_app.popup_owner_kind==PopupOwnerKind::friends&&g_app.popup_scene.owner_id==70&&
        g_app.popup_scene.item_count==6&&g_app.popup_scene.items[1].action==0xF100u+static_cast<u32>(UiFriendsAction::voice_call)&&
        g_app.popup_scene.items[2].action==0xF100u+static_cast<u32>(UiFriendsAction::nickname)&&
        utf8_equal(g_app.popup_scene.items[2].label,utf8_literal("Add Friend Nickname"))&&
        g_app.popup_scene.items[3].action==0xF100u+static_cast<u32>(UiFriendsAction::remove)&&
        g_app.popup_scene.items[5].action==0xF100u+static_cast<u32>(UiFriendsAction::ignore)&&
        (g_app.popup_scene.items[3].flags&popup_item_danger)&&seen.submissions==submitted&&seen.form_opens==opened,
        "friends confirmation: production More popup owns identity and exposes call, nickname and destructive actions without mutating");
    check(remove_relationship(utf8_literal(R"({"id":"70"})"),201,false)&&
        application_friends_popup_action(0xF100u+static_cast<u32>(UiFriendsAction::remove))&&!g_app.popup_scene.active&&
        g_app.popup_owner_kind==PopupOwnerKind::none&&seen.form_opens==opened&&seen.submissions==submitted&&application_friends_synchronize(),
        "friends confirmation: stale popup row is dismissed before confirmation or mutation");
    check(snapshot(utf8_literal(R"([{"id":"70","type":1,"user":{"id":"70","username":"friend"}}])"),202)&&
        application_friends_synchronize()&&action(UiFriendsAction::remove,70),"friends confirmation: Remove opens first owner-validated modal");
    const auto old=seen.form;cancel_form();
    check(action(UiFriendsAction::block,70)&&!old.valid(old.owner)&&!old.save(old.owner,{}),
        "friends confirmation: new modal serial rejects an older approval for the same user");
    const auto block=seen.form;const auto profile=g_app.account.status.profile_id;++g_app.account.status.profile_id;
    check(!block.valid(block.owner)&&!block.save(block.owner,{}),"friends confirmation: account switch rejects retained approval key");
    g_app.account.status.profile_id=profile;
    check(snapshot(utf8_literal(R"([{"id":"70","type":2}])"),203)&&application_friends_synchronize()&&
        !block.valid(block.owner)&&!block.save(block.owner,{}),"friends confirmation: changed relationship type rejects retained approval");cancel_form();
    check(snapshot(utf8_literal(R"([{"id":"90","type":3,"is_stranger_request":true,"user":{"id":"90","username":"removed"}}])"),204)&&
        application_friends_synchronize()&&tab(UiFriendsTab::pending)&&action(UiFriendsAction::accept,90,UiFriendsTab::pending),
        "friends confirmation: stale-ID fixture opens stranger confirmation");
    const auto removed=seen.form;
    check(remove_relationship(utf8_literal(R"({"id":"90"})"),205)&&!removed.valid(removed.owner)&&!removed.save(removed.owner,{})&&
        !application_friends_pending(100000),"friends confirmation: live removal rejects approval before request queuing");cancel_form();
    check(snapshot(utf8_literal(R"([{"id":"91","type":3,"user":{"id":"91","username":"late"}}])"),206)&&
        application_friends_synchronize()&&action(UiFriendsAction::accept,91,UiFriendsTab::pending)&&application_friends_submit(204,4300)&&
        remove_relationship(utf8_literal(R"({"id":"91"})"),207),"friends confirmation: ordinary PUT can outlive authoritative removal");
    opened=seen.form_opens;submitted=seen.submissions;
    check(response(204,400,{},0,{80013,false,false})&&seen.form_opens==opened&&seen.submissions==submitted&&
        !application_friends_pending(100000)&&scene()->phase==UiFriendsPhase::error&&action(UiFriendsAction::retry,0,UiFriendsTab::pending)&&
        application_friends_submit(205,4400)&&seen.operation==RelationshipOperation::list&&!seen.user_id&&!seen.body_bytes&&
        response(205,200,utf8_literal("[]"))&&tab(UiFriendsTab::all),
        "friends confirmation: late 80013 for removed request offers GET recovery and never confirms or resubmits stale PUT");
    check(snapshot(utf8_literal(R"([{"id":"92","type":3,"user":{"id":"92","username":"withdrawn"}}])"),208)&&
        application_friends_synchronize()&&tab(UiFriendsTab::pending)&&action(UiFriendsAction::accept,92,UiFriendsTab::pending)&&
        application_friends_submit(206,4500)&&response(206,400,{},0,{80013,false,false})&&seen.form.confirmation_only,
        "friends confirmation: server consent prompt may precede a later live withdrawal");
    const auto withdrawn=seen.form;
    check(remove_relationship(utf8_literal(R"({"id":"92"})"),209)&&!withdrawn.valid(withdrawn.owner)&&!withdrawn.save(withdrawn.owner,{}),
        "friends confirmation: withdrawal invalidates an already-open server consent prompt");cancel_form();
    opened=seen.form_opens;submitted=seen.submissions;
    check(action(UiFriendsAction::retry,0,UiFriendsTab::pending)&&seen.form_opens==opened&&
        application_friends_submit(207,4600)&&seen.operation==RelationshipOperation::list&&!seen.user_id&&!seen.body_bytes&&
        seen.submissions==submitted+1&&response(207,200,utf8_literal("[]"))&&tab(UiFriendsTab::all),
        "friends confirmation: Retry after withdrawal refreshes the list instead of reopening a stale prompt");
}
void stale_classification_runtime_fixture() noexcept {
    constexpr auto classified=utf8_literal(R"([{"id":"901","type":3,"is_stranger_request":true,"user":{"id":"901","username":"same.request"}}])");
    constexpr auto safe=utf8_literal(R"([{"id":"901","type":3,"is_stranger_request":false,"user":{"id":"901","username":"same.request"}}])");
    const auto submissions=seen.submissions;
    check(snapshot(classified,400)&&application_friends_synchronize()&&tab(UiFriendsTab::pending)&&
        action(UiFriendsAction::accept,901,UiFriendsTab::pending)&&seen.form.confirmation_only&&seen.form.valid(seen.form.owner),
        "friends classification: known unfamiliar incoming request opens current classification-bound native consent");
    const auto classified_form=seen.form;
    check(snapshot(safe,401)&&application_friends_synchronize()&&!classified_form.valid(classified_form.owner)&&
        !classified_form.save(classified_form.owner,{})&&!application_friends_pending(5700)&&seen.submissions==submissions,
        "friends classification: stranger classification change alone invalidates consent for the same type ID and relationship flags");cancel_form();
    check(action(UiFriendsAction::accept,901,UiFriendsTab::pending)&&application_friends_pending(5700)&&
        snapshot(classified,402)&&application_friends_synchronize()&&!application_friends_submit(340,5700)&&
        seen.submissions==submissions&&!application_friends_pending(100000)&&scene()->phase==UiFriendsPhase::error,
        "friends classification: queued known-safe acceptance cannot submit consent after same request becomes unfamiliar");
    check(action(UiFriendsAction::retry,0,UiFriendsTab::pending)&&application_friends_submit(341,5701)&&
        seen.operation==RelationshipOperation::list&&!seen.user_id&&!seen.body_bytes&&response(341,200,utf8_literal("[]"))&&tab(UiFriendsTab::all),
        "friends classification: stale queued consent recovers through authoritative GET instead of repeating a PUT");
}
void stale_bulk_retry_runtime_fixture() noexcept {
    constexpr auto incoming=utf8_literal(R"([{"id":"951","type":3},{"id":"952","type":3},{"id":"953","type":3},{"id":"954","type":3},{"id":"955","type":3},{"id":"956","type":3}])");
    check(snapshot(incoming,410)&&application_friends_synchronize()&&tab(UiFriendsTab::pending)&&
        action(UiFriendsAction::clear_incoming,0,UiFriendsTab::pending)&&save_form()&&application_friends_submit(350,5800)&&
        seen.operation==RelationshipOperation::clear_incoming&&response(350,500),
        "friends bulk retry: admitted incoming clear exposes explicit retry after server failure");
    check(remove_relationship(utf8_literal(R"({"id":"956"})"),411)&&action(UiFriendsAction::retry,0,UiFriendsTab::pending)&&
        application_friends_submit(351,5801)&&seen.operation==RelationshipOperation::list&&!seen.user_id&&!seen.body_bytes&&
        response(351,200,incoming),
        "friends bulk retry: explicit retry after membership change fetches GET rather than clearing a newly changed incoming scope");
    check(action(UiFriendsAction::clear_incoming,0,UiFriendsTab::pending)&&save_form()&&application_friends_submit(352,5900)&&
        response(352,429,{},6000)&&!application_friends_pending(5999)&&remove_relationship(utf8_literal(R"({"id":"956"})"),412),
        "friends bulk retry: genuine 429 preserves original bulk intent before a later live membership change");
    const auto submissions=seen.submissions;
    check(application_friends_pending(6000)&&!application_friends_submit(353,6000)&&seen.submissions==submissions&&
        scene()->phase==UiFriendsPhase::error&&action(UiFriendsAction::retry,0,UiFriendsTab::pending)&&
        application_friends_submit(354,6001)&&seen.operation==RelationshipOperation::list&&!seen.user_id&&!seen.body_bytes&&
        response(354,200,utf8_literal("[]"))&&tab(UiFriendsTab::all),
        "friends bulk retry: stale rate-limited bulk intent submits no repeated DELETE and explicit recovery uses GET");
}
// A relationships reply as GET /users/@me/relationships sends it: `friends` friends with decorated users (decoration,
// server tag, nameplate), then `blocked` blocked users with plain ones. IDs count up from `first`.
struct ListWriter {
    char* data;
    u32 used;
    void put(const char* text) noexcept { while (*text) data[used++] = *text++; }
    void id(u64 value) noexcept {
        char digits[20];u32 count = 0;
        do { digits[count++] = static_cast<char>('0' + value % 10);value /= 10; } while (value);
        while (count) data[used++] = digits[--count];
    }
};
u32 relationships_reply(char* output, u32 friends, u32 blocked, u64 first) noexcept {
    ListWriter w{output, 0};
    w.put("[");
    for (u32 i = 0; i < friends + blocked; ++i) {
        const u64 user = first + i;
        const bool decorated = i < friends;
        if (i) w.put(",");
        w.put("{\"id\":\"");w.id(user);w.put(decorated ? "\",\"type\":1" : "\",\"type\":2");
        w.put(",\"nickname\":null,\"user_ignored\":false,\"user\":{\"id\":\"");w.id(user);
        w.put("\",\"username\":\"user");w.id(user);w.put("\",\"global_name\":\"Person ");w.id(user);
        w.put("\",\"avatar\":\"14733482e560d9267c0a414b21b2fb8d\",\"discriminator\":\"0\",\"public_flags\":64,");
        if (decorated)
            w.put("\"avatar_decoration_data\":{\"asset\":\"a_d3f2a1c4b5e6f7a8b9c0d1e2f3a4b5c6\",\"sku_id\":\"1144058522808614923\","
                  "\"expires_at\":null},\"primary_guild\":{\"identity_guild_id\":\"1234567890123456789\","
                  "\"identity_enabled\":true,\"tag\":\"TAG\",\"badge\":\"0123456789abcdef0123456789abcdef\"},"
                  "\"collectibles\":{\"nameplate\":{\"sku_id\":\"1349849614353829990\",\"asset\":"
                  "\"nameplates/nameplates/twilight/\",\"label\":\"COLLECTIBLES_NAMEPLATES_TWILIGHT_A11Y\","
                  "\"palette\":\"cobalt\",\"expires_at\":null}},");
        else w.put("\"avatar_decoration_data\":null,\"primary_guild\":null,\"collectibles\":null,");
        w.put("\"display_name_styles\":null,\"clan\":null},\"is_spam_request\":false,"
              "\"since\":\"2023-02-10T01:58:05.348000+00:00\",\"stranger_request\":false}");
    }
    w.put("]");
    return w.used;
}
// The centre of the control that the scene's hit test names `target`, in whole pixels as a pointer reports it.
bool control_point(const UiFriendsTarget& target, float* x, float* y) noexcept {
    const auto* current = scene();
    if (!current) return false;
    for (u32 slot = 0; slot < current->widgets.count; ++slot) {
        const auto* layout = ui_widget_manager_layout_node(current->widgets, {static_cast<u16>(slot), current->widgets.generation});
        if (!layout) continue;
        const float cx = static_cast<float>(static_cast<i16>((layout->rectangle.left + layout->rectangle.right) * .5f));
        const float cy = static_cast<float>(static_cast<i16>((layout->rectangle.top + layout->rectangle.bottom) * .5f));
        if (ui_friends_target_equal(ui_friends_scene_hit_test(*current, cx, cy), target)) { *x = cx; *y = cy; return true; }
    }
    return false;
}
void idle_presence(u64 user) noexcept {
    GatewayClientEvent presence{};
    presence.kind = GatewayClientEventKind::dispatch;presence.dispatch_kind = GatewayClientDispatchKind::presence_update;
    presence.presence.user_id = user;presence.presence.status = GatewayClientMemberListStatus::idle;
    application_friends_gateway(presence, {});
}
// Issue #18: a mouse click on a Pending row's Accept did nothing when Gateway traffic rebuilt the list between the press
// and the release. The click sends the PUT, and the RELATIONSHIP_ADD that follows makes the row a friend.
void pointer_accept_runtime_fixture() noexcept {
    const Window window = window_test::open();
    check(window != nullptr, "friends pointer Accept: owns a headless pointer-capture fixture");
    if (!window) return;
    g_app.window = window;
    constexpr auto list = utf8_literal(R"([{"id":"1001","type":3,"user":{"id":"1001","username":"pointer.request"}},{"id":"1002","type":1,"user":{"id":"1002","username":"pointer.friend"}},{"id":"1003","type":3,"user":{"id":"1003","username":"pointer.next"}},{"id":"1004","type":3,"user":{"id":"1004","username":"pointer.other"}}])");
    float x = 0, y = 0;
    check(snapshot(list, 600, utf8_literal(R"({"friends":[{"user_id":"1002","status":"online"}]})")) &&
              application_friends_synchronize() && tab(UiFriendsTab::pending) &&
              control_point({UiFriendsAction::accept, 1001, UiFriendsTab::pending}, &x, &y),
          "friends pointer Accept: the Pending row shows its Accept button");
    const u32 submissions = seen.submissions, rows = scene()->source_revision;
    check(application_friends_window_event(window_test::pointer_down(x, y)) && window_pointer_captured(g_app.window),
          "friends pointer Accept: the press captures the pointer");
    idle_presence(1002);
    check(user_store_upsert(&g_app.account_ui->user_store, 7777, utf8_literal("Message Author")).ok() &&
              application_friends_synchronize() && scene()->source_revision != rows,
          "friends pointer Accept: Gateway traffic rebuilds the list between the press and the release");
    check(application_friends_window_event(window_test::pointer_up(x, y, PointerButton::left)) &&
              !window_pointer_captured(g_app.window) && application_friends_pending(7000),
          "friends pointer Accept: the release over the same Accept button queues the request");
    check(application_friends_submit(710, 7000) && seen.submissions == submissions + 1 &&
              seen.operation == RelationshipOperation::accept && seen.user_id == 1001 && seen.method == RestMethod::put &&
              utf8_equal({seen.target, seen.target_bytes}, utf8_literal("/api/v9/users/@me/relationships/1001")) &&
              utf8_equal({seen.body, seen.body_bytes}, utf8_literal("{}")) && context_is(kFriendsContext),
          "friends pointer Accept: the request is PUT /users/@me/relationships/1001 with the body {} from Friends");
    // Discord sends RELATIONSHIP_ADD before the 204 reply.
    UiFriendsRow value{};
    check(add_relationship(utf8_literal(R"({"id":"1001","type":1,"nickname":null,"user":{"id":"1001","username":"pointer.request"},"should_notify":false})"), 602) &&
              response(710, 204) && !application_friends_pending(100000) && scene()->phase == UiFriendsPhase::ready &&
              !scene()->status.bytes && !row(1001, &value) && scene()->source_count == 2,
          "friends pointer Accept: RELATIONSHIP_ADD and the 204 reply take the request out of Pending without an error");
    check(tab(UiFriendsTab::all) && row(1001, &value) && value.kind == UiFriendsKind::friend_user && !value.busy &&
              tab(UiFriendsTab::pending),
          "friends pointer Accept: the accepted user is a friend in All");
    check(control_point({UiFriendsAction::accept, 1003, UiFriendsTab::pending}, &x, &y) &&
              application_friends_window_event(window_test::pointer_down(x, y)) &&
              remove_relationship(utf8_literal(R"({"id":"1003"})"), 603) &&
              ui_friends_target_equal(ui_friends_scene_hit_test(*scene(), x, y), {UiFriendsAction::accept, 1004, UiFriendsTab::pending}) &&
              application_friends_window_event(window_test::pointer_up(x, y, PointerButton::left)) &&
              !application_friends_pending(100000) && seen.submissions == submissions + 1,
          "friends pointer Accept: a release over the next user's Accept, moved under the pointer, sends nothing");
    check(tab(UiFriendsTab::all), "friends pointer Accept: the fixture returns to All");
    g_app.window = nullptr;window_test::close();
}
bool button_past_edge(UiRect* button, UiRect* clip) noexcept {
    const auto* current = scene();
    for (u32 slot = 0; current && slot < current->widgets.count; ++slot) {
        const auto* layout = ui_widget_manager_layout_node(current->widgets, {static_cast<u16>(slot), current->widgets.generation});
        if (!layout || layout->rectangle.bottom <= layout->clip_rectangle.bottom ||
            layout->rectangle.right - layout->rectangle.left > 64) continue;
        *button = layout->rectangle;*clip = layout->clip_rectangle;
        return true;
    }
    return false;
}
bool cut_accept(u64* user, float* x, float* y) noexcept {
    const auto* current = scene();
    for (u32 slot = 0; current && slot < current->widgets.count; ++slot) {
        const auto* layout = ui_widget_manager_layout_node(current->widgets, {static_cast<u16>(slot), current->widgets.generation});
        if (!layout || layout->rectangle.top >= layout->clip_rectangle.bottom ||
            layout->rectangle.bottom <= layout->clip_rectangle.bottom) continue;
        const float px = static_cast<float>(static_cast<i16>((layout->rectangle.left + layout->rectangle.right) * .5f));
        const float py = static_cast<float>(static_cast<i16>((layout->rectangle.top + layout->clip_rectangle.bottom) * .5f));
        const auto hit = ui_friends_scene_hit_test(*current, px, py);
        if (hit.action != UiFriendsAction::accept) continue;
        *user = hit.user_id;*x = px;*y = py;
        return true;
    }
    return false;
}
void pointer_cut_row_runtime_fixture() noexcept {
    const Window window = window_test::open();
    check(window != nullptr, "friends cut row: owns a headless pointer-capture fixture");
    if (!window) return;
    g_app.window = window;
    constexpr auto list = utf8_literal(R"([{"id":"1250","type":1,"user":{"id":"1250","username":"cut.friend"}},{"id":"1201","type":3,"user":{"id":"1201","username":"cut.01"}},{"id":"1202","type":3,"user":{"id":"1202","username":"cut.02"}},{"id":"1203","type":3,"user":{"id":"1203","username":"cut.03"}},{"id":"1204","type":3,"user":{"id":"1204","username":"cut.04"}},{"id":"1205","type":3,"user":{"id":"1205","username":"cut.05"}},{"id":"1206","type":3,"user":{"id":"1206","username":"cut.06"}},{"id":"1207","type":3,"user":{"id":"1207","username":"cut.07"}},{"id":"1208","type":3,"user":{"id":"1208","username":"cut.08"}},{"id":"1209","type":3,"user":{"id":"1209","username":"cut.09"}},{"id":"1210","type":3,"user":{"id":"1210","username":"cut.10"}},{"id":"1211","type":3,"user":{"id":"1211","username":"cut.11"}},{"id":"1212","type":3,"user":{"id":"1212","username":"cut.12"}},{"id":"1213","type":3,"user":{"id":"1213","username":"cut.13"}},{"id":"1214","type":3,"user":{"id":"1214","username":"cut.14"}},{"id":"1215","type":3,"user":{"id":"1215","username":"cut.15"}},{"id":"1216","type":3,"user":{"id":"1216","username":"cut.16"}}])");
    u64 user = 0;UiRect button{}, clip{};float x = 0, y = 0;
    check(snapshot(list, 800, utf8_literal(R"({"friends":[{"user_id":"1250","status":"online"}]})")) &&
              application_friends_synchronize() && tab(UiFriendsTab::pending) && button_past_edge(&button, &clip),
          "friends cut row: the Pending list runs past its bottom edge");
    // Scroll so that the edge leaves only the top 12 dips of the first row past it in view. Scrolling that row into
    // view on the press would move its Accept button out from under the pointer.
    check(ui_friends_scene_scroll(scene(), button.top + 12 - clip.bottom) &&
              application_friends_synchronize() && cut_accept(&user, &x, &y),
          "friends cut row: the list's bottom edge cuts an Accept button");
    const float scroll = scene()->scroll_dips;
    const u32 submissions = seen.submissions, rows = scene()->source_revision;
    check(ui_friends_target_equal(ui_friends_scene_hit_test(*scene(), x, y), {UiFriendsAction::accept, user, UiFriendsTab::pending}) &&
              application_friends_window_event(window_test::pointer_down(x, y)) && scene()->scroll_dips == scroll,
          "friends cut row: the press focuses the cut row's Accept and leaves the list where it is");
    idle_presence(1250);
    check(application_friends_synchronize() && scene()->source_revision != rows && scene()->scroll_dips == scroll,
          "friends cut row: a rebuild while the button is held keeps the pressed row in place");
    check(application_friends_window_event(window_test::pointer_up(x, y, PointerButton::left)) &&
              application_friends_pending(9000) && application_friends_submit(730, 9000) &&
              seen.submissions == submissions + 1 && seen.operation == RelationshipOperation::accept && seen.user_id == user &&
              context_is(kFriendsContext) && response(730, 204),
          "friends cut row: the release sends the Accept of the pressed row");
    check(tab(UiFriendsTab::all), "friends cut row: the fixture returns to All");
    g_app.window = nullptr;window_test::close();
}
// The official client sends X-Context-Properties {"location":"Friends"} when a Friends row accepts, declines,
// cancels or removes, and {"location":"Spam requests modal"} from the spam requests dialog. Other requests carry
// no location.
void context_location_runtime_fixture() noexcept {
    constexpr auto list = utf8_literal(R"([{"id":"1101","type":1,"user":{"id":"1101","username":"context.friend"}},{"id":"1102","type":3,"is_stranger_request":false,"user":{"id":"1102","username":"context.declined"}},{"id":"1103","type":4,"user":{"id":"1103","username":"context.sent"}},{"id":"1104","type":3,"user_ignored":true,"user":{"id":"1104","username":"context.hidden"}},{"id":"1105","type":3,"user":{"id":"1105","username":"context.profile"}},{"id":"1106","type":3,"is_stranger_request":true,"user":{"id":"1106","username":"context.stranger"}}])");
    check(snapshot(list, 700) && application_friends_synchronize() && tab(UiFriendsTab::all),
          "friends context: publishes a friend, requests both ways, a hidden request and a stranger");
    check(action(UiFriendsAction::remove, 1101) && save_form() && application_friends_submit(720, 8000) &&
              seen.operation == RelationshipOperation::remove && seen.method == RestMethod::delete_method &&
              context_is(kFriendsContext) && response(720, 204),
          "friends context: Remove Friend from the row's More menu names Friends");
    check(tab(UiFriendsTab::pending) && action(UiFriendsAction::decline, 1102, UiFriendsTab::pending) &&
              application_friends_submit(721, 8100) && seen.operation == RelationshipOperation::remove &&
              context_is(kFriendsContext) && response(721, 204),
          "friends context: the incoming row's X names Friends");
    check(action(UiFriendsAction::cancel, 1103, UiFriendsTab::pending) && application_friends_submit(722, 8200) &&
              seen.operation == RelationshipOperation::remove && context_is(kFriendsContext) && response(722, 204),
          "friends context: the outgoing row's Cancel names Friends");
    check(action(UiFriendsAction::accept, 1106, UiFriendsTab::pending) && save_form() &&
              application_friends_submit(723, 8300) && seen.operation == RelationshipOperation::accept_stranger &&
              context_is(kFriendsContext) && response(723, 204),
          "friends context: an Accept confirmed for a stranger names Friends");
    check(action(UiFriendsAction::toggle_hidden, 0, UiFriendsTab::pending) && application_friends_requests_active() &&
              action(UiFriendsAction::accept, 1104, UiFriendsTab::pending) && application_friends_submit(724, 8400) &&
              seen.operation == RelationshipOperation::accept &&
              context_is(utf8_literal("X-Context-Properties: eyJsb2NhdGlvbiI6IlNwYW0gcmVxdWVzdHMgbW9kYWwifQ==\r\n")) &&
              response(724, 204),
          "friends context: Accept in the hidden requests dialog names the spam requests dialog");
    if (application_friends_requests_active()) application_friends_close_requests();
    check(application_friends_synchronize() && application_friends_user_action(1105, ApplicationFriendsUserAction::accept) &&
              application_friends_submit(725, 8500) && seen.operation == RelationshipOperation::accept &&
              context_is({}) && response(725, 204),
          "friends context: Accept from a profile carries no location");
    check(tab(UiFriendsTab::all) && action(UiFriendsAction::block, 1105) && save_form() &&
              application_friends_submit(726, 8600) && seen.operation == RelationshipOperation::block && context_is({}) &&
              response(726, 204),
          "friends context: Block carries no location, as the official Friends row offers no Block");
}
// The list at the realistic maximum (1,000 friends and 5,000 blocked users, about 3 MB) loads through the REST path
// into the account's user cache. A reply over the decoder's 4 MiB cap fails and keeps the list it had.
void full_list_fixture() noexcept {
    constexpr u32 friends = 1000, blocked = 5000, capacity = 5u << 20;
    char* reply = static_cast<char*>(VirtualAlloc(nullptr, capacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(reply != nullptr, "friends full list: fixture reply allocates");
    if (!reply) return;
    // The account's user cache as the client makes it, in place of the 64-user fixture store.
    UserStore& users = g_app.account_ui->user_store;
    const UserStore fixture_users = users;
    check(user_store_initialize_owned(&users, kUserCacheMaximumUsers, kUserNameBankBytes),
          "friends full list: the account's user cache reserves its storage");
    const u32 bytes = relationships_reply(reply, friends, blocked, 500000);
    check(bytes > 2u << 20 && bytes < kRelationshipsMaximumBytes,
          "friends full list: the realistic maximum is above the old 256 KiB and 2 MiB caps and within 4 MiB");
    check(tab(UiFriendsTab::all) && queue(RelationshipOperation::list) && application_friends_submit(601, 9000) &&
              seen.operation == RelationshipOperation::list && seen.method == RestMethod::get &&
              seen.response_capacity == kRelationshipsMaximumBytes,
          "friends full list: the GET asks for a large response of the decoder's cap");
    const bool loaded = response(601, 200, {reply, bytes}) && application_friends_synchronize();
    check(loaded && g_app.friends->store.count == friends + blocked && g_app.friends->ready && scene() &&
              scene()->source_count == friends,
          "friends full list: 1,000 decorated friends and 5,000 blocked users load into the list");
    bool named = users.count >= friends + blocked && !users.evictions;
    for (u32 i = 0; named && i < g_app.friends->store.count; ++i) {
        const auto& record = g_app.friends->store.records[i];
        char expected[32] = "Person ";
        const u32 digits = decimal_write(expected + 7, record.user_id);
        const auto name = relationship_display_name(record, users);
        named = name.bytes == 7 + digits && bytes_equal(name.data, expected, name.bytes);
    }
    check(named, "friends full list: every one of the 6,000 users has its name, none is unknown or evicted");
    const u32 revision = g_app.friends->store.revision;
    const u32 over = relationships_reply(reply, 0, 10000, 900000);
    check(over > kRelationshipsMaximumBytes && queue(RelationshipOperation::list) &&
              application_friends_submit(602, 9100) && response(602, 200, {reply, over}) &&
              g_app.friends->store.count == friends + blocked && g_app.friends->store.revision == revision &&
              g_app.friends->request.phase == FriendsRequestPhase::failed,
          "friends full list: a reply over the cap fails and keeps the old list");
    RestClientResponse failed{};
    failed.request_id = 603;failed.error = RestClientError::response;
    check(queue(RelationshipOperation::list) && application_friends_submit(603, 9200) &&
              application_friends_response(failed, {}) && g_app.friends->store.count == friends + blocked &&
              g_app.friends->store.revision == revision,
          "friends full list: a reply the REST client refuses (over its cap) keeps the old list");
    VirtualFree(reply, 0, MEM_RELEASE);
    user_store_release(&users);
    users = fixture_users;
}
struct Cleanup {
    ~Cleanup() noexcept {
        application_friends_release();popup_scene_release(&g_app.popup_scene);ui_scene_release(&g_app.shell_scene);
        if (g_app.account_ui) VirtualFree(g_app.account_ui, 0, MEM_RELEASE);
        g_app.account_ui = nullptr;g_app.account = {};g_app.context_focus = nullptr;
    }
};
void run() noexcept {
    Cleanup cleanup{};
    g_app.account_ui = static_cast<AccountUiRuntime*>(VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(g_app.account_ui != nullptr, "friends: owned zeroed account UI fixture allocates without credentials");
    if (!g_app.account_ui) return;
    auto& ui = *g_app.account_ui;
    check(chat_state_store_initialize(&ui.chat_state, {ui.guild_record_storage, 16}, {ui.guild_order_storage, 16},
            {ui.channel_record_storage, 64}, {ui.channel_order_storage, 64}, {ui.chat_state_name_storage, 4096}) &&
        user_bank.init(&ui.user_store) && ui_scene_initialize_bootstrap(&g_app.shell_scene)&&
        popup_scene_initialize_owned(&g_app.popup_scene,8,{popup_widgets,32},{popup_nodes,32}),
        "friends: actual state/user stores and retained shell initialize with bounded fixture backing");
    g_app.renderer_ready = true;g_app.renderer.width = 1280;g_app.renderer.height = 700;g_app.renderer.dpi = 96;
    g_app.window = nullptr;g_app.keyboard_focus_visible = true;g_app.preferences = client_preferences_defaults();
    g_app.account.instance = &account;g_app.account.status.profile_id = 4;g_account_fake.relationships = submit;
    check(snapshot(utf8_literal("[]"), 1) && application_friends_show() && scene() &&
        scene()->phase == UiFriendsPhase::ready && !scene()->source_count && !application_friends_pending(1000) && !seen.submissions,
        "friends: authoritative empty READY shows ready empty scene and never queues implicit REST GET");
    if (!scene()) return;
    constexpr auto initial = utf8_literal(R"([{"id":"10","type":1,"user":{"id":"10","username":"alice","global_name":"Alice"}},{"id":"20","type":3,"user":{"id":"20","username":"bob","global_name":"Bob"}}])");
    check(snapshot(initial, 2, utf8_literal(R"({"friends":[{"user_id":"10","status":"online"}]})")) && application_friends_show() &&
        scene() && scene()->source_count == 1 && !application_friends_pending(1000),
        "friends: real typed Gateway publisher hydrates named authoritative rows and initial presence without GET");
    if (!scene()) return;
    check(tab(UiFriendsTab::pending) && scene()->source_count == 1 &&
        action(UiFriendsAction::accept, 20, UiFriendsTab::pending) && application_friends_pending(1000),
        "friends: real pending-row Enter queues accept without optimistically changing relationship");
    UiFriendsRow before{};
    check(row(20, &before) && before.kind == UiFriendsKind::incoming && before.busy,
        "friends: queued mutation keeps authoritative incoming row and reports pending feedback");
    seen.admission = RestClientSubmitError::busy;
    check(!application_friends_submit(1, 1000) && !application_friends_pending(1099) &&
        application_friends_pending(1100) && application_friends_next_wake() == 1100 &&
        g_app.message_history_request_owner == MessageHistoryRequestOwner::none && !g_app.primary_request_id,
        "friends: false busy admission keeps fixed queued mutation and waits 100ms without claiming primary lane");
    seen.admission = RestClientSubmitError::none;
    check(application_friends_submit(2, 1100) && seen.operation == RelationshipOperation::accept &&
        seen.user_id == 20 && seen.request_id == 2 && !application_friends_pending(1200),
        "friends: accepted mutation submits actual bounded account helper once and waits for matching completion");
    check(response(999, 204) && row(20, &before) && before.kind == UiFriendsKind::incoming && before.busy,
        "friends: stale response ID cannot complete current mutation");
    check(response(2, 429, {}, 1500) && !application_friends_pending(1499) && application_friends_pending(1500) &&
        application_friends_submit(3, 1500) && response(3, 204) && tab(UiFriendsTab::all) &&
        row(20, &before) && before.kind == UiFriendsKind::friend_user && !before.busy,
        "friends: 429 uses server retry deadline and matching successful accept becomes authoritative friend");
    const auto before_block_forms=seen.form_opens;const auto before_block_submissions=seen.submissions;
    check(action(UiFriendsAction::block, 20)&&seen.form_opens==before_block_forms+1&&seen.form.confirmation_only&&
        seen.form.valid&&seen.form.valid(seen.form.owner)&&!application_friends_pending(1600)&&seen.submissions==before_block_submissions&&
        save_form()&&application_friends_submit(4,1600),
        "friends: More Block opens native confirmation and only explicit approval submits");
    const auto blocked = [](u64 id) noexcept {
        const auto* store = application_friends_relationships();
        const auto* record = store ? relationship_store_find(*store, id) : nullptr;
        return record && record->type == RelationshipType::blocked;
    };
    check(snapshot(utf8_literal(R"([{"id":"10","type":1},{"id":"20","type":2}])"), 3) &&
        application_friends_synchronize() && response(4, 204) && tab(UiFriendsTab::all) && blocked(20) &&
        !row(20, &before) && scene()->source_count == 1,
        "friends: newer Gateway membership epoch survives late successful mutation completion; blocked users list no tab");
    check(application_friends_user_action(20, ApplicationFriendsUserAction::unblock) && application_friends_submit(5, 1700) &&
        response(5, 429, {}, 1800, {0, false, true}) &&
        !application_friends_pending(100000) && !application_friends_next_wake() && scene()->phase == UiFriendsPhase::error,
        "friends: CAPTCHA rejection becomes explicit error without automatic rate-limit retry");
    check(action(UiFriendsAction::retry, 0, UiFriendsTab::all) && application_friends_submit(6, 1800) &&
        response(6, 429, {}, 1900, {40002, true, false}) && !application_friends_pending(100000) &&
        !application_friends_next_wake(),
        "friends: account verification code alone also suppresses automatic 429 retry");
    check(action(UiFriendsAction::retry, 0, UiFriendsTab::all) && application_friends_submit(60, 1900) &&
        response(60, 204) && !blocked(20) && scene()->source_count == 1,
        "friends: explicit Retry resubmits preserved operation and successful removal updates authoritative rows");
    check(tab(UiFriendsTab::add_friend) && replace_query(utf8_literal("friend.name")) && !scene()->status.bytes &&
        scene()->content->tone == UiFriendsTone::neutral && action(UiFriendsAction::add_friend, 0, UiFriendsTab::add_friend),
        "friends: typing clears the result and Send Friend Request queues the field's username");
    check(application_friends_submit(7, 2000) && seen.operation == RelationshipOperation::request &&
        utf8_equal({seen.body, seen.body_bytes}, utf8_literal("{\"username\":\"friend.name\",\"discriminator\":null}")) && response(7, 400) &&
        !application_friends_pending(100000) && scene()->phase == UiFriendsPhase::ready &&
        utf8_equal(scene()->status, utf8_literal("No user has that name. Check the spelling.")) &&
        scene()->content->tone == UiFriendsTone::danger &&
        utf8_equal(message_composer_text(*application_friends_search_model()), utf8_literal("friend.name")),
        "friends: a rejected request reports under the field, keeps the name and never invents an outgoing row");
    check(action(UiFriendsAction::add_friend, 0, UiFriendsTab::add_friend) && application_friends_submit(8, 2100) &&
        response(8, 400, {}, 0, {80000, false, false}) &&
        utf8_equal(scene()->status, utf8_literal("friend.name does not take friend requests. They have to send you one.")),
        "friends: a closed account names the user it could not reach");
    check(action(UiFriendsAction::add_friend, 0, UiFriendsTab::add_friend) && application_friends_submit(80, 2150) &&
        response(80, 400, {}, 0, {80007, false, false}) &&
        utf8_equal(scene()->status, utf8_literal("You are friends already.")),
        "friends: an existing friendship is reported as Discord words it");
    check(action(UiFriendsAction::add_friend, 0, UiFriendsTab::add_friend) && application_friends_submit(81, 2200) &&
        utf8_equal({seen.body, seen.body_bytes}, utf8_literal("{\"username\":\"friend.name\",\"discriminator\":null}")) && response(81, 204) &&
        utf8_equal(scene()->status, utf8_literal("Friend request sent to friend.name.")) &&
        scene()->content->tone == UiFriendsTone::positive && !application_friends_search_model()->bytes,
        "friends: a sent request reports success and empties the field for the next name");
    check(tab(UiFriendsTab::all) && recovery_error(4) && scene()->source_count == 1 &&
        action(UiFriendsAction::retry) && application_friends_submit(9, 2200) && seen.operation == RelationshipOperation::list,
        "friends: incomplete Gateway snapshot preserves current model and explicit recovery Retry queues GET");
    check(snapshot(utf8_literal(R"([{"id":"30","type":1,"user":{"id":"30","username":"carol"}}])"), 5) &&
        response(9, 200, utf8_literal(R"([{"id":"10","type":1}])")) && scene()->source_count == 1 && row(30, &before),
        "friends: stale GET snapshot cannot overwrite newer completed Gateway membership transaction");
    check(recovery_error(6) && action(UiFriendsAction::retry) && application_friends_submit(10, 2300) &&
        response(10, 200, utf8_literal("[{\"id\":")) && scene()->phase == UiFriendsPhase::error && scene()->source_count == 1,
        "friends: malformed bounded GET response preserves existing authoritative records and exposes Retry");
    check(action(UiFriendsAction::retry) && application_friends_submit(11, 2400),
        "friends: failed GET can be retried explicitly");
    idle_presence(30);
    check(response(11, 200, utf8_literal(R"([{"id":"30","type":1,"nickname":"REST confirmed"}])")) &&
        row(30, &before) && utf8_equal(before.display_name, utf8_literal("REST confirmed")) && before.presence == UiPresence::idle,
        "friends: presence churn does not invalidate GET membership epoch and REST preserves newer presence");
    check(recovery_error(7) && action(UiFriendsAction::retry) && application_friends_submit(12, 2500),
        "friends: recovery GET starts for oversized-response fixture");
    RestClientResponse oversized{};
    oversized.request_id = 12;oversized.error = RestClientError::response;
    oversized.body_bytes = kAccountHistoryResponseBytes + 1;
    check(application_friends_response(oversized, {}) && !application_friends_pending(100000) &&
        scene()->source_count == 1 && scene()->phase == UiFriendsPhase::error,
        "friends: oversize transport failure keeps model without hidden retry");
    check(snapshot(utf8_literal(R"([{"id":"40","type":3,"user":{"id":"40","username":"dana"}}])"), 8) &&
        application_friends_synchronize() && tab(UiFriendsTab::pending) &&
        action(UiFriendsAction::accept, 40, UiFriendsTab::pending) && application_friends_submit(13, 2600) &&
        response(13, 429, {}, 2700),
        "friends: incoming Accept receives genuine 429 before authoritative live removal");
    check(remove_relationship(utf8_literal(R"({"id":"40"})"), 9) && !row(40, &before),
        "friends: actual typed RELATIONSHIP_REMOVE removes rate-limited incoming row before retry deadline");
    const u32 stale_submissions = seen.submissions;
    check(!application_friends_pending(2699) && application_friends_pending(2700) &&
        !application_friends_submit(14, 2700) && seen.submissions == stale_submissions &&
        !application_friends_pending(100000) && !application_friends_next_wake() && scene()->phase == UiFriendsPhase::error,
        "friends: stale Accept deadline becomes explicit error without resubmitting PUT after Gateway removal");
    check(snapshot(utf8_literal(R"([{"id":"50","type":1,"user":{"id":"50","username":"elliot"}}])"), 10) &&
              application_friends_synchronize() && tab(UiFriendsTab::add_friend) &&
              replace_query(utf8_literal("pending.friend")) &&
              action(UiFriendsAction::add_friend, 0, UiFriendsTab::add_friend) &&
              application_friends_submit(15, 2800) && seen.operation == RelationshipOperation::request,
        "friends: copied username mutation is accepted before incomplete live-state marker");
    GatewayClientEvent incomplete{};
    incomplete.kind = GatewayClientEventKind::dispatch;
    incomplete.dispatch_kind = GatewayClientDispatchKind::relationship_state_incomplete;
    application_friends_gateway(incomplete, {});
    check(response(15, 204) && scene()->phase == UiFriendsPhase::error &&
        !application_friends_pending(100000) && !application_friends_next_wake() &&
        action(UiFriendsAction::retry, 0, UiFriendsTab::add_friend) &&
        application_friends_submit(16, 2900) && seen.operation == RelationshipOperation::list &&
        !seen.user_id && !seen.body_bytes,
        "friends: successful in-flight mutation preserves incomplete-state Retry and recovery GET clears old POST scope");
    check(response(16, 200, utf8_literal(R"([{"id":"50","type":1}])")) &&
        scene()->phase == UiFriendsPhase::ready && !application_friends_pending(100000) &&
        tab(UiFriendsTab::all) && scene()->source_count == 1,
        "friends: complete recovery GET clears persistent incomplete marker and restores ready rows");
    UiFriendsTarget accepted{};
    const UiFriendsTarget legal_old_row{UiFriendsAction::profile, 50, UiFriendsTab::all};
    check(ui_friends_scene_activation(*scene(), legal_old_row, &accepted) &&
        remove_relationship(utf8_literal(R"({"id":"50"})"), 11, false) &&
        !ui_friends_scene_activation(*scene(), legal_old_row, &accepted),
        "friends: authoritative live mutation invalidates a previously legal retained row before repaint");
    check(application_friends_synchronize() && !scene()->source_count,
        "friends: repaint rebinds fresh empty projection after live row invalidation");
    confirmation_runtime_fixture();stale_classification_runtime_fixture();stale_bulk_retry_runtime_fixture();
    pointer_accept_runtime_fixture();
    pointer_cut_row_runtime_fixture();
    context_location_runtime_fixture();
    full_list_fixture();
}
} // namespace maicord::friends_runtime_test

namespace maicord {
bool text_edit_layout_hit_test(const TextEditLayoutOwner&,float,float,u32*) noexcept {return false;}
ClipboardTextResult clipboard_read_utf8(const Slice<char>& output) noexcept {
    const auto& state=friends_runtime_test::seen;
    if(state.clipboard_bytes>output.count)return {0,ClipboardTextError::capacity};
    for(u32 i=0;i<state.clipboard_bytes;++i)output[i]=state.clipboard[i];
    return {state.clipboard_bytes,ClipboardTextError::none};
}
bool clipboard_write_utf8(const Utf8View& text) noexcept {
    auto& state=friends_runtime_test::seen;
    if(text.bytes>sizeof(state.clipboard)||!utf8_validate(text).valid)return false;
    for(u32 i=0;i<text.bytes;++i)state.clipboard[i]=text.data[i];state.clipboard_bytes=text.bytes;return true;
}
RestClientSubmitResult rest_client_submit_large_response(RestClient* client, const RestClientRequest& request,
                                                         u32 response_capacity) noexcept {
    friends_runtime_test::seen.response_capacity = response_capacity;
    return rest_client_submit(client, request);
}
RestClientSubmitResult rest_client_submit(RestClient*, const RestClientRequest& request) noexcept {
    auto& capture = friends_runtime_test::seen;
    ++capture.submissions;capture.request_id = request.request_id;
    capture.method=request.route.method;
    if(request.target.count>sizeof(capture.target))return {RestClientSubmitError::invalid_input};
    capture.target_bytes=request.target.count;
    for(u32 i=0;i<request.target.count;++i)capture.target[i]=static_cast<char>(request.target[i]);
    if (request.body.count > sizeof(capture.body)) return {RestClientSubmitError::body_capacity};
    capture.body_bytes = request.body.count;
    for (u32 i = 0; i < request.body.count; ++i) capture.body[i] = static_cast<char>(request.body[i]);
    if (request.extra_headers.count > sizeof(capture.headers)) return {RestClientSubmitError::invalid_input};
    capture.header_bytes = request.extra_headers.count;
    for (u32 i = 0; i < request.extra_headers.count; ++i) capture.headers[i] = static_cast<char>(request.extra_headers[i]);
    return {capture.admission};
}
void renderer_bind_friends_scene(D3D11Renderer* renderer, const UiFriendsScene* value) noexcept {
    if (renderer->friends_scene == value) return;
    renderer->friends_scene = value;renderer->interaction_text_friends_revision = ~(value ? value->revision : 0u);
}
void renderer_bind_friends_requests_scene(D3D11Renderer* renderer, const UiFriendsScene* value) noexcept {
    if(renderer->friends_requests_scene==value)return;
    renderer->friends_requests_scene=value;renderer->interaction_text_friends_requests_revision=~(value?value->revision:0u);
}
bool renderer_rebuild_content_text(D3D11Renderer* renderer, const Theme&) noexcept {
    auto& state = friends_runtime_test::seen;++state.builds;
    if (state.fail_build) return false;
    renderer->interaction_text_friends_revision = renderer->friends_scene ? renderer->friends_scene->revision : 0;
    renderer->interaction_text_friends_requests_revision=renderer->friends_requests_scene?renderer->friends_requests_scene->revision:0;
    return true;
}
namespace app_detail {
u32 application_plugins_menu_items(ApplicationPluginMenuSurface, u64, Slice<PopupItem>, u64,
                                   const ApplicationPluginMenuExtra*) noexcept { return 0; }
bool application_plugins_menu_bind() noexcept { return true; }
void application_plugins_menu_dismissed() noexcept {}
void application_plugins_own_removal(PluginOwnRemoval, u64) noexcept {}
bool application_settings_active() noexcept { return friends_runtime_test::seen.settings; }
bool synchronize_navigation_view() noexcept { return true; }
bool synchronize_selected_channel() noexcept { return true; }
bool synchronize_shell_layout() noexcept {
    return ui_scene_layout_with_metrics(&g_app.shell_scene, application_friends_active() ? UiShellView::friends : UiShellView::private_channels,
        application_friends_active() ? ui_friends_shell_layout_metrics(kUiThemeMetricsDefault)
                                     : ui_guild_channel_shell_layout_metrics(kUiThemeMetricsDefault),
        1280, 700);
}
bool refresh_account_text(bool) noexcept { return true; }
void application_composer_text_input_suspend() noexcept {}
bool application_composer_text_input_synchronize() noexcept {++friends_runtime_test::seen.input_syncs;return true;}
void application_composer_text_input_notify_layout() noexcept {++friends_runtime_test::seen.input_layouts;}
bool dismiss_popup() noexcept {popup_scene_close(&g_app.popup_scene);g_app.popup_owner_kind=PopupOwnerKind::none;return true;}
void set_popup_owner(PopupOwnerKind owner) noexcept {g_app.popup_owner_kind=owner;}
UiRect application_viewport_dips() noexcept {return {0,0,1280,700};}
bool application_profile_close() noexcept { return true; }
void application_image_viewer_close() noexcept {}
void application_tabs_note_navigation() noexcept {}
bool application_profile_open(u64 user, const UiRect&, ProfileAnchor) noexcept {
    friends_runtime_test::seen.profile_user = user;return true;
}
bool application_user_menu_open(u64, UiRect, u64, UserMenuSource, ConstSlice<PopupItem>,
                                const UiPopupFeedback*) noexcept {
    return true;
}
bool queue_private_conversation(PrivateConversationOperation operation, u64 user) noexcept {
    if (operation != PrivateConversationOperation::open) return false;
    friends_runtime_test::seen.dm_user = user;return true;
}
bool application_private_channel_call(u64 channel) noexcept {
    friends_runtime_test::seen.call_channel = channel;return true;
}
bool application_private_channel_request_busy(u64) noexcept { return false; }
bool application_private_channel_accept_request(u64) noexcept { return true; }
bool application_private_channel_ignore_request(u64) noexcept { return true; }
void application_private_channel_set_requests_mode(bool) noexcept {}
bool application_motion_hover_tick(UiMotionHover* hover, u64 id, u64 now, const UiMotionStyle& style) noexcept {
    return ui_motion_hover_tick(hover, id, now, style, true);
}
bool application_text_form_open(const ApplicationTextFormRequest& request) noexcept {
    ++friends_runtime_test::seen.form_opens;friends_runtime_test::seen.form = request;
    g_app.text_form=reinterpret_cast<ApplicationTextForm*>(&friends_runtime_test::modal_token);return true;
}
void application_text_form_cancel_owner(TextFormOwnerValid validator) noexcept {
    if(friends_runtime_test::seen.form.valid==validator)g_app.text_form=nullptr;
}
} // namespace app_detail
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_friends_runtime_entry() noexcept {
    maicord::friends_runtime_test::run();
    maicord::test_exit(maicord::friends_runtime_test::seen.failures, "Friends controller runtime");
}
