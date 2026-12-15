#include "../media/downloads.hpp"
#include "maicord/model/chat/forwarded_input.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "overlay_input.hpp"
#include "input.hpp"
#include "window_events.hpp"
#include "window_state.hpp"
#include "../chat/composer/text_edit_keys.hpp"
#include "maicord/app/shell/shortcut_registry.hpp"
#include "quick_switcher.hpp"
#include "cursor.hpp"
#include "maicord/ui/chat/messages/forward_scene.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "../voice/voice.hpp"
#include "state.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/composer/text_input.hpp"
#include "content_input.hpp"
#include "../account/friends.hpp"
#include "../media/picker.hpp"
#include "../chat/search/search.hpp"
#include "../chat/messages/pinned_messages.hpp"
#include "../account/profile.hpp"
#include "../chat/application_private_conversation.hpp"
#include "../chat/private_channel.hpp"
#include "../chat/messages/interaction.hpp"
#include "../account/account_menu.hpp"
#include "surface_motion.hpp"
#include "../settings/theme_editor.hpp"
#include "../media/video.hpp"
#include "maicord/ui/shell/quick_switcher_scene.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#if defined(__ANDROID__)
#include "../android/android.hpp"
#include "touch_shell.hpp"
#include "maicord/core/time.hpp"
#endif
#include "maicord/app/chat/private_channel_actions.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/render/text/form_surface.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/core/ascii.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#endif
#include "../account/account_ui_runtime.hpp"

#include "maicord/core/win32_kernel.hpp"
#include "maicord/platform/window/key.hpp"

namespace maicord::app_detail {
struct ApplicationQuickSwitcher {
    QuickSwitcherController controller;
    MessageComposer edit;
    UiQuickSwitcherScene scene;
    UiQuickSwitcherSource source;
    UiQuickSwitcherContent content;
    UiQuickSwitcherTarget pressed;
    char query[kQuickSwitcherQueryMaximumBytes];
    u64 identity, blink_at;
    u32 content_revision;
    bool active, focused, caret_visible, captured, dragging;
    // People picker: zero starts a conversation, otherwise people join this channel.
    u64 picker_channel;
    u64 picked[kPrivateChannelRecipientMaximum];
    u32 picker_limit;
    u8 picked_count;
    bool picker;
    char hint[64], status[32];
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page (UiQuickSwitcherContent::page): New Message lists friends, and its New Group link turns it into
    // the picker, whose back returns to it. The page shows the controller's rows in `order`: the `suggested` friends
    // first (the latest DMs), then every row by name.
    bool page, new_message;
    u8 order[kUiQuickSwitcherMaximumRows];
    u32 order_count, suggested;
#endif
};
QuickSwitcherScope quick_switcher_scope() noexcept {
    return {g_app.plugin_account_scope_serial, g_app.account.status.profile_id,
            g_app.account_ui ? g_app.account_ui->chat_state.self_user_id : 0};
}
QuickSwitcherSources quick_switcher_sources() noexcept {
    return g_app.account_ui ? QuickSwitcherSources{&g_app.account_ui->chat_state,
        &g_app.account_ui->user_store, application_friends_relationships()} : QuickSwitcherSources{};
}
namespace {
bool available() noexcept {
    const auto s = quick_switcher_scope();
    return !(application_downloads_active() || (g_app.renderer.message_forward_scene && g_app.renderer.message_forward_scene->active)) && g_app.renderer_ready && g_app.account.instance && !g_app.account.stop_failed &&
        s.account_serial && s.profile_key && s.self_user_id && !g_app.login.visible &&
        !(g_app.renderer.text_form && g_app.renderer.text_form->scene && g_app.renderer.text_form->scene->active) &&
        !application_theme_editor_active() &&
        !(g_app.renderer.settings_scene && g_app.renderer.settings_scene->active) &&
        !g_app.image_viewer.scene.active && !g_app.reaction_viewer.active;
}
void recent_scope() noexcept {
    const auto now = quick_switcher_scope();
    if (quick_switcher_scope_equal(g_app.quick_switcher_recent_scope, now)) return;
    g_app.quick_switcher_recent_scope = now;
    g_app.quick_switcher_recent_count = 0;
}
bool source_current(void* opaque) noexcept {
    const auto* q = static_cast<const ApplicationQuickSwitcher*>(opaque);
    return q && q == g_app.quick_switcher && q->active && available() &&
        quick_switcher_current(q->controller, quick_switcher_scope(), quick_switcher_sources(), q->source.revision);
}
// A person's status as the DM list shows it (ui_user_presence); unknown
// without one (group conversations).
inline UiPresence user_presence(u64 user, bool* mobile) noexcept {
    *mobile = false;
    const auto* rows = user ? application_private_channel_rows() : nullptr;
    if (!rows) return UiPresence::unknown;
    const auto presence = ui_user_presence(*rows, user);
    *mobile = ui_presence_mobile(presence, user_store_client_status(g_app.account_ui->user_store, user));
    return presence;
}
bool resolve_row(void* opaque, u32 index, UiQuickSwitcherRow* out) noexcept {
    auto* q = static_cast<ApplicationQuickSwitcher*>(opaque);
#if defined(MAICORD_TOUCH_SHELL)
    if (q->page && index < q->order_count) index = q->order[index];
#endif
    QuickSwitcherTarget target{};
    if (!source_current(q) ||
        !quick_switcher_resolve(q->controller, quick_switcher_scope(), quick_switcher_sources(), index, q->source.revision, &target)) return false;
    const auto& row = q->controller.rows[index];
    *out = {target.id, target.guild_id, target.channel_id, target.user_id, static_cast<UiQuickSwitcherKind>(target.kind),
        {row.label, row.label_bytes}, {row.detail, row.detail_bytes},
        row.recent ? utf8_literal("Recent") : Utf8View{}, {row.avatar_hash, row.avatar_hash_bytes}, true};
    if (target.kind == QuickSwitcherKind::user || target.kind == QuickSwitcherKind::private_channel)
        out->presence = user_presence(target.user_id, &out->mobile);
    if (q->picker && q->picker_channel &&
        private_channel_has_member(g_app.account_ui->chat_state, q->picker_channel, target.user_id)) {
        out->enabled = false;
        out->detail = utf8_literal("Already in the group");
    }
    return true;
}
bool toggle_pick(ApplicationQuickSwitcher& q, u64 user) noexcept {
    u32 index = 0;
    while (index < q.picked_count && q.picked[index] != user) ++index;
    if (index < q.picked_count) {
        q.picked[index] = q.picked[--q.picked_count];
        q.picked[q.picked_count] = 0;
    } else if (q.picked_count < q.picker_limit) {
        q.picked[q.picked_count++] = user;
        if (q.edit.bytes) message_composer_clear(&q.edit);
    } else return true;
    ++q.content_revision;
    return application_quick_switcher_synchronize() && application_request_frame();
}
bool confirm_picks(ApplicationQuickSwitcher& q) noexcept {
    if (!q.picker || !q.picked_count) return true;
    u64 people[kPrivateChannelRecipientMaximum];
    const u32 count = q.picked_count;
    const u64 channel = q.picker_channel;
    copy_bytes(people, q.picked, count * sizeof(u64));
    application_quick_switcher_close();
    return channel ? application_private_channel_add(channel, {people, count})
                   : application_private_channel_create({people, count});
}
void revoke_capture(ApplicationQuickSwitcher& q) noexcept {
    reset_value(&q.pressed); q.captured = q.dragging = false;
    ui_widget_manager_capture(&q.scene.widgets, ui_widget_invalid_handle());
    application_release_capture();
}
void caret_reset(ApplicationQuickSwitcher& q) noexcept {
    q.caret_visible = true;
    q.blink_at = application_caret_blink_deadline(clock_monotonic_milliseconds());
}
bool edit_ready(const TextInputTarget& target) noexcept {
    const auto* q = g_app.quick_switcher;
    return q && q->active && q->focused && available() && quick_switcher_scope_equal(q->controller.scope, quick_switcher_scope()) &&
        target.context == &q->edit && target.identity == q->identity;
}
using EditInput = ForwardedInput<edit_ready, text_input_single_line_forbidden>;
bool pointer_edit(ApplicationQuickSwitcher& q, float x, float y, bool extend) noexcept {
    const auto& layout = g_app.renderer.media_picker_layout;
    const auto text = message_composer_text(q.edit);
    u32 position = 0, byte = 0;
    if (!layout.active || layout.text_signature != text_edit_signature(text) ||
        !text_edit_layout_hit_test(layout, x, y, &position) ||
        !utf8_byte_offset_for_utf16_position(text, position, &byte)) return false;
    message_composer_set_selection(&q.edit, extend ? q.edit.anchor : byte, byte);
    return application_quick_switcher_edit_changed();
}
#if defined(MAICORD_TOUCH_SHELL)
bool page_back(ApplicationQuickSwitcher& q) noexcept;
bool page_link(ApplicationQuickSwitcher& q, UiQuickSwitcherAction action) noexcept;
#endif
bool activate(ApplicationQuickSwitcher& q, const UiQuickSwitcherTarget& selected) noexcept {
    QuickSwitcherTarget target{};
    if (selected.action == UiQuickSwitcherAction::confirm) return confirm_picks(q);
#if defined(MAICORD_TOUCH_SHELL)
    if (selected.action == UiQuickSwitcherAction::new_group || selected.action == UiQuickSwitcherAction::add_friend)
        return page_link(q, selected.action);
    const u32 index = q.page && selected.index < q.order_count ? q.order[selected.index] : selected.index;
    if (selected.action != UiQuickSwitcherAction::activate || !ui_quick_switcher_scene_current(q.scene) ||
        !quick_switcher_resolve(q.controller, quick_switcher_scope(), quick_switcher_sources(), index, selected.source_revision, &target) ||
        selected.key != target.id || selected.kind != static_cast<UiQuickSwitcherKind>(target.kind)) return true;
#else
    if (selected.action != UiQuickSwitcherAction::activate || !ui_quick_switcher_scene_current(q.scene) ||
        !quick_switcher_resolve(q.controller, quick_switcher_scope(), quick_switcher_sources(), selected.index, selected.source_revision, &target) ||
        selected.key != target.id || selected.kind != static_cast<UiQuickSwitcherKind>(target.kind)) return true;
#endif
    if (q.picker) return target.kind != QuickSwitcherKind::user || toggle_pick(q, target.user_id);
#if defined(__ANDROID__)
    const bool page = q.page;
#endif
    // Capture resolved values before close invalidates all borrowed descriptors.
#if defined(__ANDROID__)
    const bool conversation = target.kind == QuickSwitcherKind::text_channel ||
                              target.kind == QuickSwitcherKind::private_channel ||
                              target.kind == QuickSwitcherKind::group_private;
    application_android_share_picked(conversation ? target.channel_id : 0, target.kind == QuickSwitcherKind::user);
#endif
    application_quick_switcher_close();
    switch (target.kind) {
    case QuickSwitcherKind::text_channel:
    case QuickSwitcherKind::private_channel:
    case QuickSwitcherKind::group_private: return application_navigate_known_message(target.channel_id, 0);
    case QuickSwitcherKind::guild: return select_content_guild(target.guild_id);
    case QuickSwitcherKind::voice_channel: return application_voice_join(target.guild_id, target.channel_id);
    case QuickSwitcherKind::user:
        if (!queue_private_conversation(PrivateConversationOperation::open, target.user_id)) return false;
        application_friends_hide();
#if defined(__ANDROID__)
        if (page) application_touch_shell_open_chat(clock_now_microseconds());
#endif
        return synchronize_navigation_view() && synchronize_shell_layout() && refresh_account_text(true) && application_request_frame();
    }
    return true;
}
bool key_tail(UiInputKind kind, u32 key, bool repeated) noexcept {
    if (kind == UiInputKind::character && g_app.quick_switcher_held_key == 'K' && key == 11) return true;
    return ui_input_consume_key_tail(&g_app.quick_switcher_held_key, {kind, key, repeated});
}
#if defined(MAICORD_TOUCH_SHELL)
// Discord's New Message suggests the friends of the latest DMs, four of them.
constexpr u32 kPageSuggested = 4;
// The latest message of the DM with `user` (zero without one): the store's one-recipient DM channels.
u64 direct_latest(const ChatStateStore& state, u64 user) noexcept {
    const PrivateChannelStore* store = state.private_channels;
    u64 latest = 0;
    for (u32 i = 0; store && i < store->count; ++i) {
        const PrivateChannelRecord& record = store->records[i];
        if (record.recipient_count != 1 || store->recipients[record.recipient_offset] != user) continue;
        const auto* channel = chat_state_store_find_channel(state, record.id);
        if (channel && channel->type == 1) latest = maximum(latest, channel->last_message_id);
    }
    return latest;
}
// Whether row `a` sorts before row `b` by label, ignoring ASCII case.
bool label_before(const QuickSwitcherRow& a, const QuickSwitcherRow& b) noexcept {
    const u32 bytes = minimum(a.label_bytes, b.label_bytes);
    for (u32 i = 0; i < bytes; ++i) {
        const u8 x = ascii_lower(static_cast<u8>(a.label[i])), y = ascii_lower(static_cast<u8>(b.label[i]));
        if (x != y) return x < y;
    }
    return a.label_bytes < b.label_bytes;
}
// The page's rows (ApplicationQuickSwitcher::order): with New Message's empty field the suggested friends, then every
// row by name.
void page_order(ApplicationQuickSwitcher& q) noexcept {
    const QuickSwitcherController& c = q.controller;
    u32 count = 0;
    q.suggested = 0;
    if (q.new_message && !q.picker && !q.edit.bytes && g_app.account_ui) {
        u64 latest[kPageSuggested]{};
        for (u32 i = 0; i < c.count; ++i) {
            const u64 at = c.rows[i].target.kind == QuickSwitcherKind::user
                               ? direct_latest(g_app.account_ui->chat_state, c.rows[i].target.user_id) : 0;
            if (!at || (count == kPageSuggested && at <= latest[count - 1])) continue;
            u32 slot = count < kPageSuggested ? count++ : count - 1;
            for (; slot && latest[slot - 1] < at; --slot) {
                latest[slot] = latest[slot - 1];
                q.order[slot] = q.order[slot - 1];
            }
            latest[slot] = at;
            q.order[slot] = static_cast<u8>(i);
        }
        q.suggested = count;
    }
    const u32 first = count;
    for (u32 i = 0; i < c.count && count < kUiQuickSwitcherMaximumRows; ++i) {
        u32 slot = count++;
        for (; slot > first && label_before(c.rows[i], c.rows[q.order[slot - 1]]); --slot)
            q.order[slot] = q.order[slot - 1];
        q.order[slot] = static_cast<u8>(i);
    }
    q.order_count = count;
}
// The page's back (its arrow, Escape, the system's back): the New Group step returns to New Message, else the page
// closes.
bool page_back(ApplicationQuickSwitcher& q) noexcept {
    if (!(q.page && q.new_message && q.picker)) {
        application_quick_switcher_close();
        return true;
    }
    q.picker = false;
    q.picked_count = 0;
    message_composer_clear(&q.edit);
    ++q.content_revision;
    caret_reset(q);
    return application_quick_switcher_synchronize() && application_request_frame();
}
bool page_link(ApplicationQuickSwitcher& q, UiQuickSwitcherAction action) noexcept {
    if (action == UiQuickSwitcherAction::add_friend) {
        application_quick_switcher_close();
        if (!application_friends_show_add()) return false;
#if defined(__ANDROID__)
        application_touch_shell_open_chat(clock_now_microseconds());
#endif
        return true;
    }
    q.picker = true;
    q.picker_channel = 0;
    q.picker_limit = kPrivateChannelRecipientMaximum;
    q.picked_count = 0;
    message_composer_clear(&q.edit);
    ++q.content_revision;
    caret_reset(q);
    return application_quick_switcher_synchronize() && application_request_frame();
}
#endif
}
bool application_quick_switcher_active() noexcept {
    const auto* q = g_app.quick_switcher;
    return q && q->active && available() && quick_switcher_scope_equal(q->controller.scope, quick_switcher_scope());
}
MessageComposer* application_quick_switcher_edit_model() noexcept {
    return application_quick_switcher_active() ? &g_app.quick_switcher->edit : nullptr;
}
bool application_quick_switcher_edit_focused() noexcept {
    return application_quick_switcher_active() && g_app.quick_switcher->focused;
}
TextInputTarget application_quick_switcher_edit_target() noexcept {
    auto* q = g_app.quick_switcher;
    return application_quick_switcher_edit_focused() ? TextInputTarget{&q->edit, &EditInput::operations, q->identity} : TextInputTarget{};
}
UiRect application_quick_switcher_edit_bounds() noexcept {
    return application_quick_switcher_active() ? g_app.quick_switcher->scene.text : UiRect{};
}
void application_quick_switcher_edit_cancel_native_group(const TextInputTarget& t) noexcept {
    const auto* q = g_app.quick_switcher;
    if (q && t.context == &q->edit && t.operations == &EditInput::operations && t.identity == q->identity)
        EditInput::abandon(t);
}
void application_quick_switcher_close() noexcept {
    auto* q = g_app.quick_switcher;
    if (!q || !q->active) return;
    application_composer_text_input_suspend();
    revoke_capture(*q); q->active = q->focused = false; q->blink_at = 0;
    q->edit.focused = false; q->picker = false; q->picked_count = 0; q->picker_channel = 0;
#if defined(MAICORD_TOUCH_SHELL)
    q->page = q->new_message = false;
#endif
    message_composer_reset(&q->edit, 0, false);
    g_app.renderer.quick_switcher_scene = nullptr;
    if (g_app.context_focus == &q->scene.widgets) g_app.context_focus = nullptr;
    renderer_bind_focus_owner(&g_app.renderer, nullptr);
    q->scene.active = false;
    q->scene.source = nullptr;
    q->scene.content = nullptr;
    application_surface_motion_retire(RendererLayerSurface::popup);
    application_request_frame();
}
void application_quick_switcher_release() noexcept {
    application_quick_switcher_close();
    auto* q = g_app.quick_switcher;
    if (q) {
        message_composer_release(&q->edit);
        ui_quick_switcher_scene_release(&q->scene);
        g_app.quick_switcher = nullptr;
        pages_release(q);
    }
    reset_value(&g_app.quick_switcher_recent_scope);
    g_app.quick_switcher_recent_count = 0;
}
void application_quick_switcher_note_channel(u64 channel) noexcept {
    recent_scope();
    const auto bank_scope = quick_switcher_scope();
    if (!channel || !g_app.account.instance || g_app.account.stop_failed ||
        !bank_scope.account_serial || !bank_scope.profile_key || !bank_scope.self_user_id) return;
    const auto* record = chat_state_store_find_channel(g_app.account_ui->chat_state, channel);
    if (!record) return;
    u32 found = 0;
    while (found < g_app.quick_switcher_recent_count && g_app.quick_switcher_recent_channels[found] != channel) ++found;
    if (found == g_app.quick_switcher_recent_count && g_app.quick_switcher_recent_count < kQuickSwitcherRecentMaximum)
        ++g_app.quick_switcher_recent_count;
    for (u32 i = minimum(found, kQuickSwitcherRecentMaximum - 1); i > 0; --i)
        g_app.quick_switcher_recent_channels[i] = g_app.quick_switcher_recent_channels[i - 1];
    g_app.quick_switcher_recent_channels[0] = channel;
    if (g_app.quick_switcher)
        quick_switcher_visit(&g_app.quick_switcher->controller, quick_switcher_scope(), quick_switcher_sources(), channel);
}
bool application_quick_switcher_synchronize() noexcept {
    recent_scope();
    auto* q = g_app.quick_switcher;
    if (!q || !q->active) return true;
    if (!available() || !quick_switcher_scope_equal(q->controller.scope, quick_switcher_scope())) { application_quick_switcher_close(); return true; }
    const auto previous = q->controller.revision;
    if (q->picker && q->picker_channel &&
        !private_channel_member_count(g_app.account_ui->chat_state, q->picker_channel)) {
        application_quick_switcher_close();
        return true;
    }
#if defined(MAICORD_TOUCH_SHELL)
    quick_switcher_synchronize(&q->controller, quick_switcher_scope(), quick_switcher_sources(), message_composer_text(q->edit),
                               q->picker || q->new_message ? QuickSwitcherMode::friends : QuickSwitcherMode::navigation);
#else
    quick_switcher_synchronize(&q->controller, quick_switcher_scope(), quick_switcher_sources(), message_composer_text(q->edit),
                               q->picker ? QuickSwitcherMode::friends : QuickSwitcherMode::navigation);
#endif
    if (q->controller.revision != previous) revoke_capture(*q);
    q->source = {q, q->controller.count, q->controller.revision, resolve_row, source_current};
#if defined(MAICORD_TOUCH_SHELL)
    if (q->page) {
        page_order(*q);
        q->source.count = q->order_count;
    }
#endif
    const auto phase = !q->controller.count ? UiQuickSwitcherPhase::no_matches : UiQuickSwitcherPhase::ready;
    q->content = {{message_composer_text(q->edit), q->edit.anchor, q->edit.caret, true, q->focused, q->caret_visible},
        utf8_literal("Quick switcher"), utf8_literal("@ people   # channels   ! voice   * servers"),
        q->controller.phase == QuickSwitcherPhase::invalid_query ? utf8_literal("Enter a shorter search.")
        : q->controller.count ? Utf8View{} : utf8_literal("No matches"), q->content_revision, phase};
    if (q->picker) {
        const u32 left = q->picker_limit > q->picked_count ? q->picker_limit - q->picked_count : 0;
        ProtocolWriter hint{{reinterpret_cast<u8*>(q->hint), sizeof(q->hint)}, 0};
        const bool written = left ? protocol_writer_append_c_string(&hint, "You can add ") &&
                                        protocol_writer_append_u64(&hint, left) &&
                                        protocol_writer_append_c_string(&hint, left == 1 ? " more friend." : " more friends.")
                                  : protocol_writer_append_c_string(&hint, "Groups are limited to 10 members.");
        ProtocolWriter status{{reinterpret_cast<u8*>(q->status), sizeof(q->status)}, 0};
        const bool counted = !q->picked_count || (protocol_writer_append_u64(&status, q->picked_count) &&
                                                  protocol_writer_append_c_string(&status, " selected"));
        const auto* channel = q->picker_channel
            ? chat_state_store_find_channel(g_app.account_ui->chat_state, q->picker_channel) : nullptr;
        q->content.heading = utf8_literal("Select friends");
        q->content.hint = written ? Utf8View{q->hint, hint.used} : Utf8View{};
        q->content.status = counted ? Utf8View{q->status, status.used} : Utf8View{};
        q->content.picker = true;
        q->content.can_confirm = q->picked_count != 0;
        q->content.action = channel && channel->type == 3 ? utf8_literal("Add")
                            : q->picked_count > 1 || channel ? utf8_literal("Create group DM")
                                                             : utf8_literal("Create DM");
        q->content.checked = {q->picked, q->picked_count};
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (q->page) {
        q->content.page = true;
        q->content.links = q->new_message && !q->picker && !q->edit.bytes;
        q->content.suggested = q->suggested;
        q->content.heading = !q->picker ? utf8_literal("New Message")
                             : q->picker_channel ? utf8_literal("Add Friends") : utf8_literal("New Group");
#if defined(__ANDROID__)
        q->content.insets = application_touch_shell_safe_area();
#endif
    }
#endif
    if (!ui_quick_switcher_scene_update(&q->scene, &q->source, &q->content, application_viewport_dips())) return false;
    g_app.renderer.quick_switcher_scene = &q->scene;
    g_app.context_focus = &q->scene.widgets;
    ui_widget_manager_focus(&q->scene.widgets, q->scene.edit);
    return true;
}
bool application_quick_switcher_open() noexcept {
    if (!available()) return true;
    if (application_quick_switcher_active()) return true;
    application_composer_text_input_suspend();
    application_media_picker_close(); application_pinned_messages_close(); application_search_close_panel();
    application_account_menu_clear();
    if (!application_profile_close() || !dismiss_popup()) return false;
    recent_scope();
    auto* q = g_app.quick_switcher;
    if (!q) {
        q = commit_pages<ApplicationQuickSwitcher>();
        if (!q) return false;
        if (!message_composer_initialize(&q->edit, {q->query, sizeof(q->query)})) { pages_release(q); return false; }
        g_app.quick_switcher = q;
    }
    q->identity = ++g_app.quick_switcher_lifetime_serial;
    q->active = q->focused = q->edit.focused = true;
    reset_value(&q->controller);
    for (u32 i = g_app.quick_switcher_recent_count; i > 0; --i)
        quick_switcher_visit(&q->controller, quick_switcher_scope(), quick_switcher_sources(), g_app.quick_switcher_recent_channels[i - 1]);
    // An empty MRU still needs an initialized scope before publication.
    quick_switcher_synchronize(&q->controller, quick_switcher_scope(), quick_switcher_sources(), message_composer_text(q->edit));
    ++q->content_revision; caret_reset(*q);
    if (!application_quick_switcher_synchronize()) { application_quick_switcher_close(); return false; }
    application_video_blur();
    if (g_app.window) window_focus(g_app.window);
    return application_composer_text_input_synchronize() && application_request_frame();
}
bool application_quick_switcher_open_picker(u64 channel_id) noexcept {
    if (!available()) return true;
    const u32 limit = channel_id ? private_channel_capacity_left(g_app.account_ui->chat_state, channel_id)
                                 : kPrivateChannelRecipientMaximum;
    if (!limit) return true;
    if (application_quick_switcher_active()) application_quick_switcher_close();
    if (!application_quick_switcher_open() || !g_app.quick_switcher || !g_app.quick_switcher->active) return false;
    auto* q = g_app.quick_switcher;
    q->picker = true;
    q->picker_channel = channel_id;
    q->picker_limit = minimum(limit, kPrivateChannelRecipientMaximum);
    q->picked_count = 0;
#if defined(MAICORD_TOUCH_SHELL)
    q->page = true;
#endif
    ++q->content_revision;
    if (!application_quick_switcher_synchronize()) { application_quick_switcher_close(); return false; }
    return application_request_frame();
}
#if defined(MAICORD_TOUCH_SHELL)
bool application_quick_switcher_open_new_message() noexcept {
    if (!available()) return true;
    if (application_quick_switcher_active()) application_quick_switcher_close();
    if (!application_quick_switcher_open() || !g_app.quick_switcher || !g_app.quick_switcher->active) return false;
    auto* q = g_app.quick_switcher;
    q->page = q->new_message = true;
    ++q->content_revision;
    if (!application_quick_switcher_synchronize()) { application_quick_switcher_close(); return false; }
    return application_request_frame();
}
bool application_quick_switcher_page_shown() noexcept {
    return application_quick_switcher_active() && g_app.quick_switcher->page;
}
namespace {
bool page_scroll_read(void*, u64, UiScrollRange* range) noexcept {
    if (!application_quick_switcher_page_shown()) return false;
    const UiQuickSwitcherScene& scene = g_app.quick_switcher->scene;
    *range = {scene.body, scene.scroll_dips, ui_quick_switcher_scene_scroll_maximum(scene), kUiScrollLineDips, 1.0,
              0.0, scene.source_revision};
    return true;
}
bool page_scroll_write(void*, u64, double offset, bool* changed) noexcept {
    *changed = true;
    return application_quick_switcher_page_shown() &&
           ui_quick_switcher_scene_scroll(&g_app.quick_switcher->scene, static_cast<float>(offset)) &&
           application_request_frame();
}
}
UiScrollBinding application_quick_switcher_scroll_list() noexcept {
    UiScrollRange range;
    return page_scroll_read(nullptr, 0, &range) && range.maximum > 0
               ? UiScrollBinding{g_app.quick_switcher, 0x4e45574d534721ull /* 'NEWMSG!' */, page_scroll_read,
                                 page_scroll_write}
               : UiScrollBinding{};
}
void application_quick_switcher_relayout() noexcept {
    if (!application_quick_switcher_page_shown()) return;
    ++g_app.quick_switcher->content_revision;
    if (!application_quick_switcher_synchronize()) application_quick_switcher_close();
    application_request_frame();
}
#endif
inline static bool application_quick_switcher_toggle() noexcept {
    if (application_quick_switcher_active()) { application_quick_switcher_close(); return true; }
    return application_quick_switcher_open();
}
bool application_quick_switcher_edit_changed() noexcept {
    auto* q = g_app.quick_switcher;
    if (!application_quick_switcher_active()) return true;
    ++q->content_revision; caret_reset(*q);
    return application_quick_switcher_synchronize() && application_request_frame();
}
bool application_quick_switcher_input(UiInputKind kind, u32 key, bool repeated) noexcept {
    if (key_tail(kind, key, repeated)) return true;
    if (kind == UiInputKind::key_down && shortcut_matches(ShortcutAction::quick_switcher, shortcut_chord_from_keyboard(key)) &&
        available()) {
        if (!repeated) { g_app.quick_switcher_held_key = key; application_quick_switcher_toggle(); }
        return true;
    }
    auto* q = g_app.quick_switcher;
    if (!q || !q->active) return false;
    if (!application_quick_switcher_active()) { application_quick_switcher_close(); return true; }
    if (kind == UiInputKind::key_up) return true;
    const bool ctrl_raw = application_control_down(), alt = application_alt_down();
    const bool control = ctrl_raw && !alt, shift = application_shift_down();
    if (kind == UiInputKind::character) {
        if (control || (alt && !ctrl_raw) || key < 32 || (key >= 127 && key <= 159) || key == 0x2028 || key == 0x2029 || key > 0xffff) return true;
        if (!q->edit.history) message_composer_enable_history(&q->edit, 2048);
        if (message_composer_insert_utf16(&q->edit, static_cast<u16>(key), clock_monotonic_milliseconds()) == MessageComposerResult::changed)
            application_quick_switcher_edit_changed();
        return true;
    }
    if (kind != UiInputKind::key_down && kind != UiInputKind::system_key_down) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (key == key::escape) { g_app.quick_switcher_held_key = key; page_back(*q); return true; }
#else
    if (key == key::escape) { g_app.quick_switcher_held_key = key; application_quick_switcher_close(); return true; }
#endif
    if (key == key::enter) {
        g_app.quick_switcher_held_key = key;
        if (!repeated && !application_composer_text_input_composing())
            activate(*q, q->picker && control ? UiQuickSwitcherTarget{UiQuickSwitcherAction::confirm}
                                              : ui_quick_switcher_scene_selected(q->scene));
        return true;
    }
    if (key == key::up || key == key::down || key == key::page_up || key == key::page_down) {
        ui_quick_switcher_scene_move(&q->scene, key == key::up ? UiQuickSwitcherMove::previous :
            key == key::down ? UiQuickSwitcherMove::next : key == key::page_up ? UiQuickSwitcherMove::page_previous : UiQuickSwitcherMove::page_next);
        application_request_frame(); return true;
    }
    MessageComposerResult result = MessageComposerResult::unchanged;
    if (control && key == 'V') {
        result = message_composer_paste_line(&q->edit, kQuickSwitcherQueryMaximumBytes,
                                             text_input_single_line_forbidden, false);
    } else {
        if (key == key::backspace) g_app.quick_switcher_held_key = key;
        message_composer_edit_key(&q->edit, key, control, shift, &result);
    }
    if (result == MessageComposerResult::changed) application_quick_switcher_edit_changed();
    return true;
}
bool application_quick_switcher_filter(const WindowEvent& event) noexcept {
    if (!input_plain_key(event)) return false;
    const auto kind = event.type == EventType::key_down ? UiInputKind::key_down : UiInputKind::key_up;
    const bool repeated = input_key_was_down(event);
    const u32 key = event.key.key;
    if (key_tail(kind, key, repeated)) return true;
    if (event.type == EventType::key_down &&
        shortcut_matches(ShortcutAction::quick_switcher, shortcut_chord_from_keyboard(key)) && available())
        return application_quick_switcher_input(kind, key, repeated);
    return false;
}
bool application_quick_switcher_window_event(const WindowEvent& event) noexcept {
    auto* q = g_app.quick_switcher;
    if (!q || !q->active) return false;
    if (!application_quick_switcher_active()) { application_quick_switcher_close(); return false; }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        UiPoint point{};
        if (!client_cursor_dip(event, &point)) return false;
        application_set_cursor(ui_quick_switcher_scene_cursor(q->scene, point.x, point.y));
        return true;
    }
    if (input_focus_lost(event) || event.type == EventType::capture_lost || event.type == EventType::cancel_input) {
        revoke_capture(*q); q->blink_at = 0; q->caret_visible = false; ++q->content_revision;
        application_request_frame(); return false;
    }
    if (event.type == EventType::focus_changed) { caret_reset(*q); ++q->content_revision; application_request_frame(); return false; }
    if (event.type == EventType::context_menu || input_side_button(event) || input_double(event) ||
        input_horizontal_wheel(event)) return true;
    if (!input_press(event) && !input_release(event) && event.type != EventType::pointer_move && !input_vertical_wheel(event)) return false;
    if (input_vertical_wheel(event)) {
        ui_quick_switcher_scene_scroll(&q->scene, q->scene.scroll_dips -
            event.wheel.dy120 / 120.0f * kUiQuickSwitcherRowHeight * 3);
        application_request_frame(); return true;
    }
    const float x = client_dip_x(event), y = client_dip_y(event);
    if (event.type == EventType::pointer_move) {
        if (q->dragging && input_held(event)) pointer_edit(*q, x, y, true);
        else { bool changed = false; ui_quick_switcher_scene_set_hover(&q->scene, x, y, &changed); if (changed) application_request_frame(); }
        return true;
    }
    const auto hit = ui_quick_switcher_scene_hit_test(q->scene, x, y);
    if (input_press(event)) {
        q->pressed = hit; q->captured = true; q->dragging = hit.action == UiQuickSwitcherAction::edit;
        if (q->dragging) pointer_edit(*q, x, y, input_shift(event));
        if (g_app.window) window_capture_pointer(g_app.window);
        return true;
    }
    const auto pressed = q->pressed; const bool captured = q->captured;
    revoke_capture(*q);
    if (captured && pressed.action == hit.action && pressed.key == hit.key && pressed.source_revision == hit.source_revision) {
#if defined(MAICORD_TOUCH_SHELL)
        if (hit.action == UiQuickSwitcherAction::close) page_back(*q);
        else if (hit.action == UiQuickSwitcherAction::activate || hit.action == UiQuickSwitcherAction::confirm ||
                 hit.action == UiQuickSwitcherAction::new_group || hit.action == UiQuickSwitcherAction::add_friend)
            activate(*q, hit);
#else
        if (hit.action == UiQuickSwitcherAction::close) application_quick_switcher_close();
        else if (hit.action == UiQuickSwitcherAction::activate || hit.action == UiQuickSwitcherAction::confirm)
            activate(*q, hit);
#endif
    }
    return true;
}
u64 application_quick_switcher_caret_wake() noexcept {
    return application_quick_switcher_edit_focused() && application_window_keyboard_focus() ? g_app.quick_switcher->blink_at : 0;
}
void application_quick_switcher_tick(u64 now) noexcept {
    auto* q = g_app.quick_switcher;
    if (!q || !deadline_due(now, application_quick_switcher_caret_wake())) return;
    q->caret_visible = !q->caret_visible; ++q->content_revision;
    q->blink_at = application_caret_blink_deadline(now);
    application_request_frame();
}
}
