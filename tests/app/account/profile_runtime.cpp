#include "account/profile.hpp"
#include "../../support/ui_scene_fixtures.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "../../support/account_module_fake.hpp"
#include "shell/state.hpp"
#include "shell/content_page.hpp"
#include "account/account_presentation.hpp"
#include "account/friends.hpp"
#include "chat/private_channel.hpp"
#include "plugins/plugins.hpp"
#include "account/profile_editor.hpp"
#include "account/user_actions.hpp"
#include "voice/voice.hpp"
#include "maicord/app/guild/account_guild_admin.hpp"
#include "maicord/core/json_scan.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/platform/window/clipboard.hpp"
#include "../../../src/app/chat/messages/history_decode.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/platform/window/key.hpp"
#include "chat/game_lookup.hpp"
#include "settings/settings.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/app/gateway/client.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "../../support/test_user_bank.hpp"

namespace maicord::profile_runtime_test {
using namespace app_detail;
u32 failures, mutations, reads;
// How often the card asked for a note, and how many profile reads it had sent by the last ask.
u32 notes_asked, reads_at_note;
u8 read_operation;
u64 read_user, read_guild, request_id;
RestClient rest;
RestClientSubmitError admission;
RestRouteKey route;
u8 target[128], body[2048];
u32 target_bytes, body_bytes;
char read_value[64];
u32 read_value_bytes;
char opened_url[128], content_url[128];
u32 opened_url_bytes, opened, content_url_bytes, content_opened;
// The command index the profile's Commands read, and the last insertion.
u64 command_channel, inserted_application, inserted_command;
bool opened_trusted;
// The message field's emoji popout: where it opened, for whom, and how often it was closed.
UiRect field_picker_anchor;
u64 field_picker_owner;
u32 field_picker_closes;
// Games the profile asked the game cache for (bit: id - 500) and the game whose profile opened.
u32 wanted_games;
u64 opened_game;
GuildRecord guild;
u16 guild_order;
RoleRecord roles[21];
u8 names[21 * 8];
PopupItem popup_items[100];
PopupRowWidget popup_rows[100];
UiWidget popup_widgets[210];
UiLayoutNode popup_nodes[210];
// The session's self status snapshot, and the DM rows' presence source (none: the fake returns null).
GatewayClientSelfStatusSnapshot self_status;
const UiPrivateRowSource* private_rows;
// The frame the shared motion host would arm after its last tick (0: none).
u64 motion_wake;

void check(bool passed, const char* label) noexcept {
    test_check(&failures, passed, label);
}
bool same(ConstSlice<u8> bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(bytes.data), bytes.count}, expected);
}
RestClientSubmitResult WINAPI submit_roles(void*, const GuildAdminRequest* request, u64 id) noexcept {
    return account_guild_admin_submit(&rest, request, id);
}
RestClientSubmitResult WINAPI read_profile(void*, u64 user, u64 server, u64 id, u8 operation,
                                           Utf8View value) noexcept {
    ++reads;
    read_user = user;
    read_guild = server;
    read_operation = operation;
    request_id = id;
    read_value_bytes = value.bytes <= sizeof(read_value) ? value.bytes : 0;
    copy_bytes(read_value, value.data, read_value_bytes);
    // Activity reads (5 and 6) carry IDs or a session; the others nothing.
    check(operation >= 5 || !value.bytes, "profile runtime: profile and effect reads carry no mutation payload");
    // The real account bridge accepts profile operations 0..6 only.
    return {operation <= 6 ? RestClientSubmitError::none : RestClientSubmitError::invalid_input};
}
GatewayClientSelfStatusSnapshot WINAPI read_self_status(void*) noexcept {
    return self_status;
}
bool click(ProfileAction action, u64 id = 0) noexcept {
    auto& scene = g_app.profile->scene;
    for (u32 i = 0; i < scene.part_count; ++i) {
        const auto& part = scene.parts[i];
        if (part.action != action || (id && part.target != id))
            continue;
        const auto* node = ui_widget_manager_layout_node(scene.widgets, part.widget);
        if (!node)
            return false;
        const UiPoint center{(node->rectangle.left + node->rectangle.right) * .5f,
                             (node->rectangle.top + node->rectangle.bottom) * .5f};
        const auto hit = profile_scene_hit_test(scene, center.x, center.y);
        if (hit.slot != part.widget.slot || hit.generation != part.widget.generation)
            return false;
        return application_profile_pointer(UiButtonPointerEvent::press, center) &&
               application_profile_pointer(UiButtonPointerEvent::release, center);
    }
    return false;
}
bool click_badge(u16 source) noexcept {
    auto& scene = g_app.profile->scene;
    for (u32 i = 0; i < scene.part_count; ++i) {
        const auto& part = scene.parts[i];
        if (part.media != ProfileMediaKind::badge || part.source != source)
            continue;
        const auto* node = ui_widget_manager_layout_node(scene.widgets, part.widget);
        if (!node)
            return false;
        const UiPoint center{(node->rectangle.left + node->rectangle.right) * .5f,
                             (node->rectangle.top + node->rectangle.bottom) * .5f};
        return profile_scene_action(scene, profile_scene_hit_test(scene, center.x, center.y)) ==
                   ProfileAction::badge &&
               application_profile_pointer(UiButtonPointerEvent::press, center) &&
               application_profile_pointer(UiButtonPointerEvent::release, center);
    }
    return false;
}
bool choose_add() noexcept {
    if (!click(ProfileAction::choose_roles) || !g_app.popup_scene.active)
        return false;
    auto& p = *g_app.profile;
    for (u32 i = 0; i < p.menu_role_count; ++i)
        if (p.menu_roles[i] == 200)
            return application_profile_menu_activate(p.menu_items[i].action);
    return false;
}
// Text actions take the pointer only on their drawn ink (absent without a
// renderer), so they are pressed from the keyboard.
bool press(ProfileAction action) noexcept {
    auto& scene = g_app.profile->scene;
    for (u32 i = 0; i < scene.part_count; ++i) {
        const auto& part = scene.parts[i];
        if (part.action == action)
            return ui_widget_manager_focus(&scene.widgets, part.widget) &&
                   application_profile_key(key::enter, true, false) &&
                   application_profile_key(key::enter, false, false);
    }
    return false;
}
bool retry() noexcept {
    return press(ProfileAction::retry);
}
void response(u16 status, Utf8View json = {}) noexcept {
    RestClientResponse reply{};
    reply.request_id = request_id;
    reply.status_code = status;
    // The DETAILS dispatcher releases the lane before the controller reply.
    g_app.details_request_owner = MessageHistoryRequestOwner::none;
    g_app.details_request_id = 0;
    check(application_profile_response(reply, json),
          "profile runtime: actual controller handles its response");
}
constexpr auto kBefore = utf8_literal(
    R"({"user":{"id":"42","username":"fixture"},"guild_member":{"roles":["100","101","102","103","104","105","106","107","108","109","110","111","112","113","114","115","116","117"]}})");
constexpr auto kAfter = utf8_literal(
    R"({"user":{"id":"42","username":"fixture"},"guild_member":{"roles":["100","101","102","103","104","105","106","107","108","109","110","111","112","113","114","115","116","117","200"]}})");
bool role_request(RestMethod method) noexcept {
    return same({target, target_bytes}, utf8_literal("/api/v9/guilds/7/members/42/roles/200")) &&
           !body_bytes && route.method == method && route.major == RestMajorParameter::guild &&
           route.major_key == 7;
}
bool setup() noexcept {
    g_app.account_ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    g_app.profile = static_cast<ApplicationProfile*>(
        VirtualAlloc(nullptr, sizeof(ApplicationProfile), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!g_app.account_ui || !g_app.profile)
        return false;
    auto& state = g_app.account_ui->chat_state;
    state.guilds = &guild;
    state.guild_order = &guild_order;
    state.guild_count = 1;
    state.roles = roles;
    state.role_count = 21;
    state.names = names;
    state.name_bank_bytes = sizeof(names);
    state.self_user_id = 99;
    state.selected_guild_id = 7;
    guild.id = 7;
    guild.owner_id = 1;
    guild.permissions_resolved = guild.member_roles_known = true;
    guild.base_permissions = kPermissionManageRoles;
    for (u32 i = 0; i < 21; ++i) {
        roles[i].id = i == 0 ? 7 : i < 19 ? 99 + i : i == 19 ? 200 : 300;
        roles[i].guild_id = 7;
        roles[i].position = i;
        roles[i].name_offset = i * 8;
        roles[i].name_bytes = 4;
        copy_bytes(names + i * 8, "Role", 4);
    }
    roles[20].self_assigned = true;
    g_account_fake.guild_admin = submit_roles;
    g_account_fake.profile_get = read_profile;
    auto& p = *g_app.profile;
    if (!application_profile_decode_into(g_app.account_ui->profile_decode, kBefore, 42, 7, p.data) ||
        !popup_scene_initialize(&g_app.popup_scene, {popup_items, 100}, {popup_rows, 100},
                                {popup_widgets, 210}, {popup_nodes, 210}))
        return false;
    p.scene.phase = ProfilePhase::ready;
    p.scene.reduced_motion = true;
    return profile_scene_open(&p.scene, &p.data, &state, &g_app.account_ui->user_store, 99,
                              {700, 100, 720, 120}, application_viewport_dips());
}
// The account's own profile (issue 20). Opened from a DM, from a server whose member row shows an older status,
// and from the account panel, it shows the status that the session publishes. The DM path knows no presence for
// this user.
void own_status(const UiRect& anchor) noexcept {
    static GuildMemberRecord member_records[2];
    static u32 member_order[2];
    auto& p = *g_app.profile;
    auto& state = g_app.account_ui->chat_state;
    auto& members = g_app.account_ui->guild_member_store;
    const UiPrivateRowSource rows{&state, &g_app.account_ui->user_store, nullptr, nullptr};
    private_rows = &rows;
    g_app.account.instance = reinterpret_cast<void*>(1);
    g_app.account.status.profile_id = 4;
    self_status = {};
    self_status.profile_id = 4;
    self_status.self_user_id = 99;
    self_status.available = self_status.authoritative = true;
    self_status.status = GatewayUserStatus::idle;
    g_account_fake.self_status_snapshot = read_self_status;
    const bool member_row =
        guild_member_store_initialize(&members, {member_records, 2}, {member_order, 2}) &&
        guild_member_store_upsert(&members, state, 7, 99, {}, {}, false, GuildMemberStatus::dnd).ok();
    constexpr auto own = utf8_literal(R"({"user":{"id":"99","username":"me"}})");
    state.selected_guild_id = 7;
    const bool server = application_profile_open(99, anchor) && application_profile_submit(600);
    const UiPresence in_server = p.scene.presence;
    response(200, own);
    state.selected_guild_id = 0;
    const bool direct = application_profile_open(99, anchor) && application_profile_submit(601);
    const UiPresence in_direct = p.scene.presence;
    response(200, own);
    check(member_row && server && direct && in_server == UiPresence::idle && in_direct == UiPresence::idle,
          "profile runtime: the own profile shows the saved status from a DM and from a server");
    self_status.status = GatewayUserStatus::dnd;
    check(application_profile_open(99, anchor, ProfileAnchor::account) && p.scene.phase == ProfilePhase::ready &&
              p.scene.presence == UiPresence::busy,
          "profile runtime: the cached own profile shows a new status from the account panel");
    self_status.status = GatewayUserStatus::invisible;
    check(application_profile_open(99, anchor) && p.scene.presence == UiPresence::offline,
          "profile runtime: the own profile in a DM shows Invisible only when it is the saved status");
    self_status.status = GatewayUserStatus::online;
    self_status.idle = true;
    check(application_profile_open(99, anchor) && p.scene.presence == UiPresence::idle,
          "profile runtime: the own profile shows Idle while the user is away with Online saved");
    // A status was never chosen: the session publishes Online, in the DM, in the server and from the account panel.
    self_status.authoritative = self_status.idle = false;
    self_status.status = GatewayUserStatus::invisible;
    const bool unsaved_direct = application_profile_open(99, anchor) && p.scene.presence == UiPresence::online;
    const bool unsaved_panel =
        application_profile_open(99, anchor, ProfileAnchor::account) && p.scene.presence == UiPresence::online;
    state.selected_guild_id = 7;
    check(unsaved_direct && unsaved_panel && application_profile_open(99, anchor) &&
              p.scene.presence == UiPresence::online,
          "profile runtime: without a saved status the own profile shows Online from a DM, a server and the panel");
    self_status.idle = true;
    check(application_profile_open(99, anchor) && p.scene.presence == UiPresence::idle,
          "profile runtime: without a saved status the own profile shows Idle while the user is away");
    self_status.idle = false;
    // Before the session is ready nothing is published: the member row does not stand in.
    self_status.available = false;
    check(application_profile_open(99, anchor) && p.scene.presence == UiPresence::unknown,
          "profile runtime: before the session is ready the own profile shows no member row status");
    check(application_profile_close(), "profile runtime: the own profile closes");
    g_account_fake.self_status_snapshot = nullptr;
    g_app.account.instance = nullptr;
    g_app.account.status.profile_id = 0;
    private_rows = nullptr;
}
// A content page under the profile, as the Server Hub and Channels & Roles show. Its one card fills the column. A
// click on the card opens a member's profile, as the hub's member rows do.
constexpr u32 kPageCard = 0x4855'0001u;
u32 page_activations;
void page_build(UiStoreBuilder& builder, float) noexcept {
    auto& card = builder.open(UiStoreKind::card);
    card.action = kPageCard;
    builder.spacer(0, 800);
    builder.close();
}
void page_activate(u32 action, const UiRect&) noexcept {
    ++page_activations;
    if (action == kPageCard)
        application_profile_open(46, {600, 300, 640, 340});
}
const UiSettingsAvatarMedia* page_media(u32) noexcept {
    return nullptr;
}
bool page_stale() noexcept {
    return false;
}
constexpr ContentPageOwner kPage{
    0x4855, page_build, page_activate, page_media, page_stale, kContentPageColumnMaximum, 16};
// A pointer event in the order of the window procedure: its chain asks the page first, then its switch gives the
// press, move or release to the profile.
bool page_pointer(EventType type, UiPoint point) noexcept {
    WindowEvent event{};
    event.type = type;
    event.button = static_cast<u8>(PointerButton::left);
    event.pointer.x = point.x;
    event.pointer.y = point.y;
    if (application_content_page_window_event(event))
        return true;
    return application_profile_pointer(type == EventType::pointer_down ? UiButtonPointerEvent::press
                                       : type == EventType::pointer_up  ? UiButtonPointerEvent::release
                                                                        : UiButtonPointerEvent::move,
                                       point);
}
// A move, press and release at `point`. True when a handler took the press and the release.
bool page_click(UiPoint point) noexcept {
    page_pointer(EventType::pointer_move, point);
    return page_pointer(EventType::pointer_down, point) && page_pointer(EventType::pointer_up, point);
}
// The center of the profile's part with `action`. False when the profile has no such part or the part does not lie
// over the page's card.
bool profile_part(ProfileAction action, UiPoint* point) noexcept {
    const auto& scene = g_app.profile->scene;
    for (u32 i = 0; i < scene.part_count; ++i) {
        const auto* node = ui_widget_manager_layout_node(scene.widgets, scene.parts[i].widget);
        if (scene.parts[i].action != action || !node)
            continue;
        *point = {(node->rectangle.left + node->rectangle.right) * .5f,
                  (node->rectangle.top + node->rectangle.bottom) * .5f};
        UiCursor cursor{};
        return application_content_page_cursor(point->x, point->y, &cursor) && cursor == UiCursor::hand;
    }
    return false;
}
// The profile over a content page takes the pointer before the page.
void page_under_profile() noexcept {
    auto& p = *g_app.profile;
    g_app.renderer.dpi = 96;
    g_app.account_ui->chat_state.selected_guild_id = 7;
    constexpr auto member = utf8_literal(R"({"user":{"id":"46","username":"member"},)"
                                         R"("mutual_friends":[{"id":"5","username":"pal"}],"mutual_friends_count":1})");
    const UiPoint card{400, 500};
    const bool opened = application_content_page_open(&kPage) && page_click(card) && page_activations == 1 &&
                        p.scene.active && p.scene.presentation == ProfilePresentation::popout &&
                        application_profile_submit(700) && read_user == 46;
    response(200, member);
    UiPoint friends{};
    check(opened && p.scene.phase == ProfilePhase::ready && profile_part(ProfileAction::friends, &friends),
          "profile runtime: a click on the page opens a profile over the page's card");
    g_app.context_focus = nullptr;
    check(page_click(friends) && p.scene.active && p.scene.presentation == ProfilePresentation::modal &&
              p.scene.section == ProfileTab::friends && page_activations == 1 && !g_app.context_focus,
          "profile runtime: the profile's mutual friend button over the page opens its full profile, not the page");
    UiPoint close{};
    check(profile_part(ProfileAction::close, &close) && page_click(close) && !p.scene.active &&
              page_activations == 1 && !g_app.context_focus,
          "profile runtime: the profile's close button over the page closes it, and the page does nothing");
    check(page_click(card) && page_activations == 2 && p.scene.active,
          "profile runtime: after the profile closes, a click on the page acts again");
    application_profile_close();
    // The page's header held its title alone: closing it lays the shell out again for the channel's own header.
    g_app.pane_layout_pending = false;
    application_content_page_close();
    check(g_app.pane_layout_pending, "profile runtime: closing the page lays the channel's header out again");
    g_app.renderer.dpi = 0;
}
// Issue 30: a card that opens on its profile GET sends that GET before it asks for the user's note, so its bio and
// mutual servers arrive one round trip sooner. The note still loads after it, and a cached card asks for it at once.
void profile_before_note(const UiRect& anchor) noexcept {
    auto& p = *g_app.profile;
    const u32 asked = notes_asked, before = reads;
    const bool held = application_profile_open(48, anchor) && p.scene.phase == ProfilePhase::loading &&
                      notes_asked == asked && p.scene.note_loading;
    const bool sent = application_profile_submit(800) && reads == before + 1 && read_operation == 0 && read_user == 48;
    check(held && sent && notes_asked == asked + 1 && reads_at_note == before + 1,
          "profile runtime: an opening card sends its profile GET before it asks for the note");
    response(200, utf8_literal(R"({"user":{"id":"48","username":"bot"}})"));
    check(p.scene.phase == ProfilePhase::ready && application_profile_close() && application_profile_open(48, anchor) &&
              p.scene.phase == ProfilePhase::ready && notes_asked == asked + 2,
          "profile runtime: a cached card asks for the note at once");
    application_profile_close();
}
// Issue #30: a popout with two activities stacks them, the second peeking below the first. The pointer over the
// stack parts it in the official 200 ms (kUiMotionCardStack; the first card 2 DIPs up, the peek 2 DIPs lower) and
// back when it leaves. Once settled, the motion asks for no frame and nothing lays out again.
void card_stack_hover(const UiRect& anchor) noexcept {
    auto& p = *g_app.profile;
    constexpr auto presence =
        utf8_literal(R"({"activities":[{"type":0,"name":"Mossrun"},{"type":2,"name":"Tunes"}]})");
    u32 structurals[64];
    UserActivitySet set{};
    bool has = false;
    const auto scan = json_scan_structurals_avx1(presence, {structurals, 64});
    const bool stored = scan.ok() &&
                        user_activities_decode({presence, {structurals, scan.count}},
                                               {presence, 0, JsonValueKind::object}, 49, &set, &has) &&
                        user_activity_upsert(&g_app.account_ui->user_store.activities, set);
    const bool opened = stored && application_profile_open(49, anchor) && application_profile_submit(900) &&
                        read_user == 49;
    response(200, utf8_literal(R"({"user":{"id":"49","username":"stacked"}})"));
    // No entrance slide: only the stack moves the cards.
    p.scene.reduced_motion = true;
    profile_scene_layout(&p.scene, p.scene.viewport, true);
    const auto cards = [&](bool peek) noexcept {
        for (u32 i = 0; i < p.scene.part_count; ++i) {
            const auto& part = p.scene.parts[i];
            const auto* node = ui_widget_manager_layout_node(p.scene.widgets, part.widget);
            if (node && (peek ? part.look == ProfileLook::peek : part.media == ProfileMediaKind::activity_card))
                return node->rectangle;
        }
        return UiRect{};
    };
    const UiRect front = cards(false), back = cards(true);
    const UiPoint over{(front.left + front.right) * .5f, (front.top + front.bottom) * .5f};
    check(opened && ui_rect_has_area(front) && ui_rect_has_area(back) && back.bottom == front.bottom + 8 &&
              ui_rect_contains(p.scene.stack, over.x, over.y),
          "profile runtime: two activities stack, the second peeking 8 DIPs below the first");
    const u64 t = 10'000;
    application_profile_pointer(UiButtonPointerEvent::move, over);
    application_profile_tick(t);
    const bool started = p.scene.stack_hovered && motion_wake == t + kUiTransitionFrameMs;
    application_profile_tick(t + 100);
    const float halfway = cards(false).top;
    application_profile_tick(t + 200);
    const UiRect lifted = cards(false), dropped = cards(true);
    check(started && halfway < front.top && halfway > front.top - 2 && lifted.top == front.top - 2 &&
              lifted.bottom == front.bottom - 2 && dropped.bottom == back.bottom + 2 &&
              ui_rect_width(lifted) == ui_rect_width(front) && ui_rect_width(dropped) == ui_rect_width(back) &&
              !motion_wake,
          "profile runtime: over the stack, the first card rises 2 DIPs and the peek reaches 2 DIPs lower in 200 ms");
    const u32 revision = p.scene.revision;
    application_profile_tick(t + 1'000);
    check(!motion_wake && p.scene.revision == revision,
          "profile runtime: a settled stack asks for no frame and lays nothing out");
    application_profile_pointer(UiButtonPointerEvent::move, {1, 1});
    application_profile_tick(t + 2'000);
    const bool returning = !p.scene.stack_hovered && motion_wake == t + 2'000 + kUiTransitionFrameMs;
    application_profile_tick(t + 2'200);
    const u32 rest = p.scene.revision;
    application_profile_tick(t + 3'000);
    check(returning && ui_rect_equal(cards(false), front) && ui_rect_equal(cards(true), back) && !motion_wake &&
              p.scene.revision == rest,
          "profile runtime: the pointer leaving returns the stack to rest, and then it is idle");
    // The stack also parts while the keyboard focus is in it (the official :focus-within). Tab reaches the first
    // card, which keeps the focus through the relayouts of the move; Tab past the stack returns it to rest.
    const auto focus_in_stack = [&]() noexcept {
        const auto* node = ui_widget_manager_layout_node(p.scene.widgets, p.scene.widgets.focused);
        return node && ui_rect_contains(p.scene.stack, (node->rectangle.left + node->rectangle.right) * .5f,
                                        (node->rectangle.top + node->rectangle.bottom) * .5f);
    };
    const auto focused = [&]() noexcept {
        const auto* part = profile_scene_part(p.scene, p.scene.widgets.focused);
        return part ? part->action : ProfileAction::none;
    };
    u32 tabs = 0;
    while (tabs++ < p.scene.part_count && focused() != ProfileAction::card)
        application_profile_key(key::tab, true, false);
    application_profile_tick(t + 4'000);
    const bool parting = motion_wake == t + 4'000 + kUiTransitionFrameMs;
    application_profile_tick(t + 4'100);
    application_profile_tick(t + 4'200);
    check(parting && focused() == ProfileAction::card && p.scene.focus_visible && !p.scene.stack_hovered &&
              cards(false).top == front.top - 2 && cards(true).bottom == back.bottom + 2 && !motion_wake,
          "profile runtime: keyboard focus on the first card parts the stack, and the card keeps the focus");
    while (tabs++ < 2 * p.scene.part_count && focus_in_stack())
        application_profile_key(key::tab, true, false);
    application_profile_tick(t + 5'000);
    application_profile_tick(t + 5'200);
    check(!focus_in_stack() && ui_rect_equal(cards(false), front) && ui_rect_equal(cards(true), back) && !motion_wake,
          "profile runtime: keyboard focus past the stack returns it to rest");
    application_profile_close();
}
void run() noexcept {
    const bool initialized = setup();
    check(initialized, "profile runtime: real profile scene opens with an eighteen-role member snapshot");
    if (!initialized)
        return;
    auto& p = *g_app.profile;
    check(choose_add() && p.pending && p.scene.roles_busy,
          "profile runtime: pointer picker activation queues the selected role");
    admission = RestClientSubmitError::busy;
    check(application_profile_submit(100) && mutations == 1 && reads == 0 && p.pending &&
              g_app.details_request_owner == MessageHistoryRequestOwner::none &&
              !application_profile_submit(199),
          "profile runtime: a busy role request keeps its intent and waits for admission retry");
    admission = RestClientSubmitError::none;
    check(application_profile_submit(200) && mutations == 2 && reads == 0 && !p.pending &&
              role_request(RestMethod::put) &&
              g_app.details_request_owner == MessageHistoryRequestOwner::user_profile,
          "profile runtime: picker adds only the selected role without replacing eighteen held roles");
    response(204);
    check(p.pending && !p.scene.roles_busy &&
              application_profile_submit(201) && reads == 1 && read_operation == 0 && read_user == 42 &&
              read_guild == 7,
          "profile runtime: accepted roles trigger the normal profile GET on the same member and guild");
    response(200, kAfter);
    check(p.scene.phase == ProfilePhase::ready && p.data.role_count == 19 && p.data.roles[18] == 200 &&
              click(ProfileAction::remove_role, 200) && application_profile_submit(202) && mutations == 3 &&
              role_request(RestMethod::delete_method),
          "profile runtime: refreshed profile exposes a working remove hit and preserves every other role");
    response(403);
    check(p.scene.phase == ProfilePhase::failed && p.data.role_count == 19 && !p.scene.roles_busy &&
              retry() &&
              application_profile_submit(203) && mutations == 3 && read_operation == 0,
          "profile runtime: rejected mutation keeps the snapshot and retry refreshes authoritative roles");
    response(200, kAfter);
    check(click(ProfileAction::remove_role, 200) && application_profile_submit(204) && mutations == 4 &&
              role_request(RestMethod::delete_method),
          "profile runtime: removal remains usable after a failed request and refresh");
    response(204);
    check(application_profile_submit(205) && read_operation == 0,
          "profile runtime: successful removal refetches the authoritative profile");
    response(200, kBefore);
    check(p.scene.phase == ProfilePhase::ready && p.data.role_count == 18 && choose_add(),
          "profile runtime: reconciled removal makes the role assignable again");
    admission = RestClientSubmitError::invalid_input;
    check(application_profile_submit(206) && !p.pending && !p.scene.roles_busy &&
              p.scene.phase == ProfilePhase::failed,
          "profile runtime: local submission refusal clears busy and exposes recovery");
    admission = RestClientSubmitError::none;
    check(retry() && application_profile_submit(207) && read_operation == 0,
          "profile runtime: local refusal can refresh the profile without reopening");
    response(200, kBefore);
    check(choose_add(), "profile runtime: picker remains usable after local rejection");
    const u32 sent = mutations;
    guild.base_permissions = 0;
    check(application_profile_submit(208) && mutations == sent && !p.pending && !p.scene.roles_busy,
          "profile runtime: permission revoked after clicking blocks the role request before transport");
    guild.base_permissions = kPermissionManageRoles;
    p.scene.phase = ProfilePhase::ready;
    // A capped snapshot: the roles past the decoded ones are unknown (zero) ids.
    clear_bytes(p.data.roles + p.data.role_count, (128 - p.data.role_count) * sizeof(u64));
    p.data.role_count = 128;
    profile_scene_layout(&p.scene, p.scene.viewport, true);
    check(
        choose_add() && application_profile_submit(209) && mutations == sent + 1 &&
            role_request(RestMethod::put),
        "profile runtime: a capped role snapshot changes only the selected role, preserving unknown roles");
    response(204);
    check(application_profile_submit(210), "profile runtime: capped snapshot mutation refreshes normally");
    response(200, utf8_literal(R"({"user":{"id":"42","username":"fixture"}})"));
    check(p.data.role_count == 0 && choose_add() && application_profile_submit(211) &&
              mutations == sent + 2 && role_request(RestMethod::put),
          "profile runtime: omitted member roles never cause a whole-list replacement");
    response(204);
    check(application_profile_submit(212), "profile runtime: omitted-role mutation refetches normally");
    response(200, kBefore);
    p.effect_pending = true;
    p.data.effect_sku_id = 555;
    check(application_profile_submit(213) && read_operation == 4 && read_user == 555,
          "profile runtime: effect metadata continues to use its existing profile operation");
    response(404);

    // A card without artwork asks once for its application's icon; a custom
    // button fetches its URL from the activity's metadata.
    constexpr auto presence = utf8_literal(R"({"activities":[{"type":0,"name":"Mossrun","application_id":"55",
        "session_id":"abc","buttons":["Open"]}]})");
    u32 structurals[512];
    UserActivitySet set{};
    bool has = false;
    const auto scan = json_scan_structurals_avx1(presence, {structurals, 512});
    auto& users = g_app.account_ui->user_store;
    const bool stored = scan.ok() &&
                        user_activities_decode({presence, {structurals, scan.count}},
                                               {presence, 0, JsonValueKind::object}, 42, &set, &has) &&
                        user_activity_upsert(&users.activities, set);
    ++users.revision;
    profile_scene_layout(&p.scene, p.scene.viewport, true);
    check(stored && p.scene.missing_icon_count == 1 && application_profile_submit(214) && read_operation == 5 &&
              utf8_equal({read_value, read_value_bytes}, utf8_literal("55")),
          "profile runtime: a card without art fetches its public application");
    response(200, utf8_literal(R"([{"id":"55","name":"Mossrun","icon":"beef"}])"));
    check(p.applications.count == 1 && p.applications.entries[0].id == 55 &&
              utf8_equal(p.applications.entries[0].icon.view(), utf8_literal("beef")) && !p.scene.missing_icon_count &&
              !application_profile_submit(215),
          "profile runtime: the icon is remembered and not asked for again");
    check(click(ProfileAction::activity_button) && p.metadata_pending && application_profile_submit(216) &&
              read_operation == 6 && read_user == 42 && read_guild == 55 &&
              utf8_equal({read_value, read_value_bytes}, utf8_literal("abc")),
          "profile runtime: a custom button asks for the activity's metadata");
    response(200, utf8_literal(R"({"button_urls":["https://example.invalid/open"]})"));
    check(!p.metadata_pending && opened == 1 && !opened_trusted &&
              utf8_equal({opened_url, opened_url_bytes}, utf8_literal("https://example.invalid/open")),
          "profile runtime: the button opens its URL through the link warning");
    // A badge with a link opens it through the content link rules; one
    // without does nothing, and the card stays open.
    constexpr auto badges = utf8_literal(
        R"({"user":{"id":"42","username":"fixture"},"badges":[)"
        R"({"id":"premium","description":"Subscriber since Jan 1, 2020","icon":"aa","link":"https://discord.com/settings/premium"},)"
        R"({"id":"legacy_username","description":"Originally known as fixture#0001","icon":"bb"}]})");
    const bool laid = application_profile_decode_into(g_app.account_ui->profile_decode, badges, 42, 7, p.data) &&
                      profile_scene_layout(&p.scene, p.scene.viewport, true);
    const u32 links = opened;
    check(laid && click_badge(0) && content_opened == 1 && opened == links &&
              utf8_equal({content_url, content_url_bytes}, utf8_literal("https://discord.com/settings/premium")) &&
              p.scene.active,
          "profile runtime: a badge click opens its link through the content link rules");
    check(laid && click_badge(1) && content_opened == 1 && p.scene.active,
          "profile runtime: a badge without a link opens nothing");
    // The message field's emoji button opens the field popout beside the card for this user; the chosen emoji
    // lands in the field, which keeps its focus. (The fixture card was opened without application_profile_open,
    // which gives the field its storage.)
    p.message.focused = false;
    const auto grin = utf8_literal("\xF0\x9F\x98\x80");
    const bool field = p.message.text || message_composer_initialize_owned(&p.message);
    check(laid && field && p.scene.edit.active && click(ProfileAction::emoji) && field_picker_owner == 42 &&
              ui_rect_equal(field_picker_anchor, p.scene.rectangle),
          "profile runtime: the message field's emoji button opens the field picker beside the card");
    check(p.message.focused && application_profile_insert_message_text(grin) &&
              utf8_equal(message_composer_text(p.message), grin),
          "profile runtime: the field keeps its focus and the picked emoji fills it");
    message_composer_clear(&p.message);
    // A verified bot: its check carries "Verified App", the popout lists its
    // Commands for the selected channel, its servers open the full profile's
    // Mutual Servers tab (Activity, Mutual Servers), and a chip closes the
    // profile before filling the composer.
    constexpr auto bot = utf8_literal(
        R"({"user":{"id":"42","username":"helper","discriminator":"8797","bot":true,"public_flags":65536},)"
        R"("user_profile":{"bio":"hi"},"mutual_guilds":[{"id":"7"}],)"
        R"("application":{"id":"55","popular_application_command_ids":["902","901"]}})");
    g_app.account_ui->chat_state.selected_channel_id = 900;
    p.loaded_at = 1000;
    g_app.account_ui->active_channel_id = 900;
    const bool bot_laid = application_profile_decode_into(g_app.account_ui->profile_decode, bot, 42, 7, p.data);
    application_profile_synchronize();
    u32 chips = 0;
    bool verified_hint = false;
    for (u32 i = 0; i < p.scene.part_count; ++i) {
        chips += p.scene.parts[i].action == ProfileAction::command;
        verified_hint |= p.scene.parts[i].action == ProfileAction::hint &&
                         utf8_equal(p.scene.parts[i].hint, utf8_literal("Verified App"));
    }
    check(bot_laid && command_channel == 900 && p.commands.count == 2 && p.commands.commands[0].id == 902 &&
              chips == 2 && verified_hint,
          "profile runtime: a bot popout lists its popular commands and its verified check's hint");
    check(click(ProfileAction::servers) && p.scene.presentation == ProfilePresentation::modal && p.scene.tab == 1,
          "profile runtime: a bot's servers open its full profile on Mutual Servers");
    bool server_row = false, friends_tab = false;
    for (u32 i = 0; i < p.scene.part_count; ++i) {
        server_row |= p.scene.parts[i].action == ProfileAction::open_server;
        friends_tab |= p.scene.parts[i].action == ProfileAction::friends;
    }
    check(server_row && !friends_tab, "profile runtime: a bot's full profile has Mutual Servers and no Mutual Friends");
    check(click(ProfileAction::command) && !p.scene.active && inserted_application == 55 && inserted_command == 902,
          "profile runtime: a command chip closes the profile and fills the composer");
    // A member of the selected server whose roles the viewer neither sees nor edits, wearing a server tag:
    // the popout menu's View Full Profile turns the card into that member's full profile in the same server,
    // laid out with every text part placed, and never reopens the popout.
    guild.base_permissions = 0;
    constexpr auto member = utf8_literal(
        R"({"user":{"id":"43","username":"tagged","global_name":"Tagged Member",)"
        R"("primary_guild":{"identity_guild_id":"9","identity_enabled":true,"tag":"YURI","badge":null}},)"
        R"("guild_member":{"nick":"Server Nick","roles":[]}})");
    const UiRect anchor{600, 300, 640, 340};
    const bool popout = application_profile_open(43, anchor) &&
                        p.scene.presentation == ProfilePresentation::popout && application_profile_submit(300) &&
                        read_operation == 0 && read_user == 43 && read_guild == 7;
    response(200, member);
    const bool full = application_profile_view_full(43, anchor);
    bool placed = p.scene.part_count > 0, nick = false;
    for (u32 i = 0; i < p.scene.part_count; ++i) {
        const auto* node = ui_widget_manager_layout_node(p.scene.widgets, p.scene.parts[i].widget);
        if (p.scene.parts[i].text.bytes)
            placed &= node && ui_rect_has_area(node->rectangle);
        nick |= utf8_equal(p.scene.parts[i].text, utf8_literal("Server Nick"));
    }
    check(popout && full && p.scene.active && p.scene.presentation == ProfilePresentation::modal &&
              p.data.user_id == 43 && p.data.guild_id == 7 && placed && nick,
          "profile runtime: View Full Profile opens the same member's full profile, laid out, not the popout");
    const u32 closes = field_picker_closes;
    check(application_profile_close() && !p.scene.active && field_picker_closes == closes + 1,
          "profile runtime: the full profile closes, and its message field's emoji popout with it");
    // A profile GET that fails (404 Unknown User): the card stays open on what the client cached, the name, and the
    // notice, and its full profile lays out the same way.
    static TestUserBank<4, 256> user_bank;
    const bool cached = user_bank.init(&users) &&
                        user_store_upsert(&users, 44, utf8_literal("Cached Name")).ok();
    const bool requested = cached && application_profile_open(44, anchor) && application_profile_submit(400) &&
                           read_operation == 0 && read_user == 44 && read_guild == 7;
    response(404, utf8_literal(R"({"message":"Unknown User","code":10013})"));
    const auto shows = [&](Utf8View text) noexcept {
        bool found = false, laid = p.scene.part_count > 0;
        for (u32 i = 0; i < p.scene.part_count; ++i) {
            const auto* node = ui_widget_manager_layout_node(p.scene.widgets, p.scene.parts[i].widget);
            if (p.scene.parts[i].text.bytes)
                laid &= node && ui_rect_has_area(node->rectangle);
            found |= utf8_equal(p.scene.parts[i].text, text);
        }
        return found && laid;
    };
    const auto notice = utf8_literal("Unable to load parts of profile");
    const bool fallback = requested && p.scene.active && p.scene.phase == ProfilePhase::failed &&
                          p.scene.http_status == 404 && shows(utf8_literal("Cached Name")) && shows(notice);
    check(fallback && application_profile_view_full(44, anchor) &&
              p.scene.presentation == ProfilePresentation::modal && shows(utf8_literal("Cached Name")) &&
              shows(notice),
          "profile runtime: a 404 profile shows the cached card and its full profile, never a blank one");
    check(application_profile_close(), "profile runtime: the failed card closes");
    // The Board: a profile with game widgets asks the game cache for every game, its full profile opens on Board
    // (eight covers, Show more for the ninth), and a cover opens that game's profile in place of the full profile.
    constexpr auto board = utf8_literal(
        R"({"user":{"id":"45","username":"gamer"},"widgets":[{"id":"1","data":{"type":"played_games","games":[)"
        R"({"game_id":"501"},{"game_id":"502"},{"game_id":"503"},{"game_id":"504"},{"game_id":"505"},)"
        R"({"game_id":"506"},{"game_id":"507"},{"game_id":"508"},{"game_id":"509"}]}}]})");
    const auto covers = [&]() noexcept {
        u32 n = 0;
        for (u32 i = 0; i < p.scene.part_count; ++i)
            n += p.scene.parts[i].media == ProfileMediaKind::widget_game;
        return n;
    };
    wanted_games = 0;
    const bool board_read = application_profile_open(45, anchor) && application_profile_submit(500) && read_user == 45;
    response(200, board);
    check(board_read && wanted_games == 0x3FE && application_profile_view_full(45, anchor) &&
              p.scene.section == ProfileTab::widgets && p.scene.tab == 0 && covers() == 8 &&
              shows(utf8_literal("Board")) && shows(utf8_literal("Games I Like")) && shows(utf8_literal("Show more")),
          "profile runtime: game widgets open the full profile on Board with eight covers and Show more");
    check(press(ProfileAction::widget_more) && covers() == 9 && shows(utf8_literal("Show less")),
          "profile runtime: Show more lists every game");
    check(click(ProfileAction::activity) && p.scene.section == ProfileTab::activity && p.scene.tab == 1 &&
              shows(utf8_literal("gamer doesn’t have any activity to share here")) &&
              click(ProfileAction::widgets) && p.scene.tab == 0,
          "profile runtime: the tabs switch between Board and Activity, an empty Activity says so");
    check(click(ProfileAction::game, 503) && !p.scene.active && opened_game == 503,
          "profile runtime: a Board game opens its game profile in place of the full profile");
    own_status(anchor);
    page_under_profile();
    profile_before_note(anchor);
    card_stack_hover(anchor);
    application_profile_release();
    VirtualFree(g_app.account_ui, 0, MEM_RELEASE);
    g_app.account_ui = nullptr;
}
} // namespace maicord::profile_runtime_test

namespace maicord {
ClipboardTextResult clipboard_read_utf8(const Slice<char>&) noexcept {
    profile_runtime_test::check(false, "profile runtime: role actions do not read the clipboard");
    return {0, ClipboardTextError::unavailable};
}
bool clipboard_write_utf8(const Utf8View&) noexcept {
    profile_runtime_test::check(false, "profile runtime: role actions do not write the clipboard");
    return false;
}
RestClientSubmitResult rest_client_submit(RestClient*, const RestClientRequest& request) noexcept {
    using namespace profile_runtime_test;
    ++mutations;
    route = request.route;
    request_id = request.request_id;
    target_bytes = request.target.count;
    body_bytes = request.body.count;
    if (target_bytes > sizeof(target) || body_bytes > sizeof(body))
        return {RestClientSubmitError::invalid_input};
    copy_bytes(target, request.target.data, target_bytes);
    copy_bytes(body, request.body.data, body_bytes);
    return {admission};
}
RestClientSubmitResult rest_client_submit_large(RestClient* client,
                                                const RestClientRequest& request) noexcept {
    return rest_client_submit(client, request);
}
RestClientSubmitResult rest_client_submit_large_response(RestClient* client,
                                                         const RestClientRequest& request, u32) noexcept {
    return rest_client_submit(client, request);
}
bool rest_client_cancel(RestClient*, u64) noexcept {
    return true;
}
// No renderer: the page binds to no draw slot.
void renderer_bind_content_page(D3D11Renderer*, const UiStoreScene*, u64) noexcept {}
bool renderer_rebuild_content_text(D3D11Renderer*, const Theme&) noexcept {
    return true;
}
bool text_edit_layout_hit_test(const TextEditLayoutOwner&, float, float, u32*) noexcept {
    return false;
}
namespace app_detail {
// The synced settings are not loaded here: the status shows as the session publishes it.
bool application_user_settings_group(u32, ConstSlice<u8>*, bool*) noexcept {
    return false;
}
bool application_user_settings_replace_group(u32, ConstSlice<u8>) noexcept {
    return false;
}
UiRect application_viewport_dips() noexcept {
    return {0, 0, 1280, 900};
}
bool refresh_account_text(bool) noexcept {
    return true;
}
bool refresh_popup_text() noexcept {
    return true;
}
void set_popup_owner(PopupOwnerKind kind) noexcept {
    g_app.popup_owner_kind = kind;
}
bool dismiss_popup() noexcept {
    popup_scene_close(&g_app.popup_scene);
    set_popup_owner(PopupOwnerKind::none);
    return true;
}
void application_composer_text_input_suspend() noexcept {
}
bool application_composer_text_input_composing() noexcept {
    return false;
}
void end_message_composer_pointer_selection() noexcept {
}
void end_message_text_selection() noexcept {
}
// The shared motion host as the client runs it with motion allowed; it records the frame it would arm.
float application_motion_tick(UiMotionTransition* transition, const UiMotionScope& scope, float target, u64 now_ms,
                              const UiMotionStyle& style) noexcept {
    if (!transition->scope.owner)
        ui_motion_transition_reset(transition, scope, target);
    ui_motion_transition_tick(transition, scope, target, now_ms, style, false);
    profile_runtime_test::motion_wake = ui_motion_transition_next_wake(*transition, scope, false);
    return transition->value;
}
void application_surface_motion_retire(RendererLayerSurface) noexcept {
}
// No window: the full profile closes at once.
bool application_surface_motion_exit(RendererLayerSurface, void (*)() noexcept) noexcept {
    return false;
}
const RelationshipStore* application_friends_relationships() noexcept {
    return nullptr;
}
bool application_friends_user_relation(u64, u8*) noexcept {
    return false;
}
bool application_friends_user_action(u64, ApplicationFriendsUserAction) noexcept {
    return false;
}
u32 application_commands_for_application(u64 channel, u64 application, Slice<ApplicationRootCommand> output,
                                         bool* loading) noexcept {
    using namespace profile_runtime_test;
    command_channel = channel;
    *loading = false;
    static const ApplicationRootCommand roots[]{{utf8_literal("info"), utf8_literal("About"), 901, false, false},
                                                {utf8_literal("json"), utf8_literal("JSON"), 902, false, false}};
    if (application != 55 || output.count < 2)
        return 0;
    output[0] = roots[0];
    output[1] = roots[1];
    return 2;
}
u32 application_commands_catalog_revision() noexcept {
    return 1;
}
bool application_commands_insert(u64 application, u64 command, Utf8View) noexcept {
    profile_runtime_test::inserted_application = application;
    profile_runtime_test::inserted_command = command;
    return true;
}
const UiPrivateRowSource* application_private_channel_rows() noexcept {
    return profile_runtime_test::private_rows;
}
bool application_profile_editor_open(ProfileEditorTab, u64) noexcept {
    return false;
}
bool application_media_picker_open_field(UiRect anchor, u64 owner) noexcept {
    profile_runtime_test::field_picker_anchor = anchor;
    profile_runtime_test::field_picker_owner = owner;
    return true;
}
void application_media_picker_close_field() noexcept {
    ++profile_runtime_test::field_picker_closes;
}
bool application_user_menu_open(u64, UiRect, u64, UserMenuSource, ConstSlice<PopupItem>,
                                const UiPopupFeedback*) noexcept {
    return false;
}
Utf8View application_user_note(u64, bool* loading) noexcept {
    ++profile_runtime_test::notes_asked;
    profile_runtime_test::reads_at_note = profile_runtime_test::reads;
    if (loading)
        *loading = false;
    return {};
}
bool application_user_note_edit(u64, Utf8View) noexcept {
    return true;
}
void application_user_note_flush(u64) noexcept {
}
bool application_user_note_failed(u64) noexcept {
    return false;
}
bool application_guild_card_open(u64, UiRect) noexcept {
    return false;
}
bool application_plugin_surfaces_activate(u64, const PluginSurfaceTarget&, u64) noexcept {
    return false;
}
bool application_open_content_url(const Utf8View& url) noexcept {
    using namespace profile_runtime_test;
    ++content_opened;
    content_url_bytes = url.bytes <= sizeof(content_url) ? url.bytes : 0;
    copy_bytes(content_url, url.data, content_url_bytes);
    return true;
}
bool application_link_open(Utf8View url, bool trusted) noexcept {
    using namespace profile_runtime_test;
    ++opened;
    opened_trusted = trusted;
    opened_url_bytes = url.bytes <= sizeof(opened_url) ? url.bytes : 0;
    copy_bytes(opened_url, url.data, opened_url_bytes);
    return true;
}
bool select_content_guild(u64) noexcept {
    return false;
}
const GatewayClientVoiceSnapshot* application_voice_call() noexcept {
    return nullptr;
}
bool application_voice_join(u64, u64) noexcept {
    return true;
}
const GameStore* application_games() noexcept {
    return nullptr;
}
void game_lookup_want(u64 id) noexcept {
    if (id > 500 && id < 532)
        profile_runtime_test::wanted_games |= 1u << (id - 500);
}
u32 game_lookup_revision() noexcept {
    return 0;
}
bool application_game_profile_open(u64 id) noexcept {
    profile_runtime_test::opened_game = id;
    return true;
}
bool application_settings_open_page(UiPageKey) noexcept {
    return true;
}
bool queue_private_conversation(PrivateConversationOperation, u64) noexcept {
    return false;
}
bool queue_profile_scroll(bool, i32) noexcept {
    return false;
}
void update_scrollbar_hover(float, float) noexcept {
}
// The content page's host: the panels it closes are absent, and its viewport is the whole window.
void application_thread_browser_close() noexcept {
}
bool application_search_close_panel() noexcept {
    return true;
}
void application_pinned_messages_close() noexcept {
}
UiRect application_thread_browser_viewport() noexcept {
    return application_viewport_dips();
}
bool application_settings_active() noexcept {
    return false;
}
} // namespace app_detail
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_profile_runtime_entry() noexcept {
    maicord::profile_runtime_test::run();
    maicord::test_process_exit(maicord::profile_runtime_test::failures ? 1 : 0);
}
