#include "interaction_internal.hpp"
#include "../../guild/folders.hpp"
#include "../../guild/hidden_channel.hpp"
#include "../../shell/click_count.hpp"
#include "../../account/login/action_captcha.hpp"
#include "feedback.hpp"
#include "../../shell/retained_projection.hpp"
#include "maicord/ui/shell/navigation_context.hpp"
#include "maicord/ui/chat/messages/author.hpp"
#include "../../plugins/surface_host.hpp"
#include "../../account/profile.hpp"
#include "../composer/commands.hpp"
#include "../composer/attachments.hpp"
#include "../../shell/content_input.hpp"
#include "../../shell/tabs.hpp"
#include "../../shell/scrolling.hpp"
#include "maicord/core/time.hpp"
#include "maicord/ui/chat/messages/text_selection.hpp"
#include "maicord/ui/layout/virtual_list.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/core/text_bank.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/shell/text_presentation.hpp"
#include "../../guild/menu.hpp"
#include "../../shell/touch_layout.hpp"
#endif

namespace maicord::app_detail {
namespace interaction_detail {

UnreadContextTarget unread_popup;

ThreadMenuScope thread_menu_scope;

ThreadBrowserMenuScope browser_menu_scope;

MessageThreadCreationMenuScope creation_menu_scope;
bool creation_menu_current(const MessageThreadCreationMenuScope& source) noexcept {
    const auto* ui = g_app.account_ui;
    const auto* parent = ui ? chat_state_store_find_channel(ui->chat_state, source.parent) : nullptr;
    const auto* message = application_message_record(source.message);
    return source.available && ui && source.account == g_app.plugin_account_scope_serial &&
           source.profile == g_app.account.status.profile_id &&
           source.self == ui->chat_state.self_user_id && source.parent == ui->active_channel_id &&
           parent && parent->generation == source.channel_generation && message &&
           message->channel_id == source.parent && message->generation == source.message_generation &&
           message->revision == source.message_revision &&
           message->delivery == MessageDeliveryState::authoritative;
}

}
namespace {

bool thread_menu_current(const ApplicationThreadActionTicket& source) noexcept {
    if (!thread_menu_scope.active || source.thread_id != thread_menu_scope.ticket.thread_id ||
        !application_thread_actions_current(source) || !g_app.account_ui)
        return false;
    return thread_menu_scope.from_header
               ? g_app.account_ui->active_channel_id == source.thread_id
               : channel_context_row_current(g_app.account_ui->navigation_view,
                                             g_app.shell_navigation_scene, source.thread_id) &&
                     channel_context_target_current(g_app.account_ui->chat_state, source.thread_id,
                                                    source.channel_generation, source.channel_revision);
}

}
namespace interaction_detail {

bool thread_menu_action(u32 action) noexcept {
    const auto ids = kApplicationThreadMenuActions;
    return action == ids.check_status || action == ids.join || action == ids.leave ||
           action == ids.unarchive || action == ids.retry || action == ids.cancel;
}
ApplicationThreadHeaderActivationSource thread_menu_activation_source() noexcept {
    auto source = application_thread_header_activation_source(nullptr, thread_menu_scope.ticket);
    source.popup = &g_app.popup_scene;
    source.menu_actions = kApplicationThreadMenuActions;
    source.current = [](void*, const ApplicationThreadActionTicket& ticket) noexcept {
        return thread_menu_current(ticket);
    };
    return source;
}
UnreadContextSource unread_source(UnreadContextKind kind, u64 id, bool retry) noexcept {
    auto* ui = g_app.account_ui;
    const bool available = kind == UnreadContextKind::message
                               ? application_read_state_message_unread_available(id)
                               : kind == UnreadContextKind::channel &&
                                     (retry ? application_read_state_channel_unread_retry_available(id)
                                            : application_read_state_channel_unread_available(id));
    return {g_app.plugin_account_scope_serial,
            g_app.account.status.profile_id,
            ui ? ui->chat_state.self_user_id : 0,
            g_app.account.instance,
            ui ? &ui->chat_state : nullptr,
            &g_app.message_view.store,
            &g_app.message_scene,
            ui ? &ui->navigation_view : nullptr,
            &g_app.shell_navigation_scene,
            &g_app.popup_scene,
            available};
}

}
namespace {

bool unread_popup_capture(UnreadContextKind kind, u64 id, bool enabled, u32 action) noexcept {
    UnreadContextTarget next{};
    if (enabled &&
        !unread_context_capture(unread_source(kind, id, action == popup_action_retry_channel_unread), kind,
                                id, &next, action)) {
        reset_value(&unread_popup);
        dismiss_popup();
        return false;
    }
    unread_popup = next;
    return true;
}

bool show_message_text_selection() noexcept {
    renderer_set_message_text_selection(&g_app.renderer, g_app.message_text_selection);
    if (!refresh_account_text(true)) {
        log_write(LogLevel::error, "ui", "message_text_selection_rebuild_failed");
        return false;
    }
    application_request_frame();
    return true;
}

// Moves the focus to where a held drag is (client pixels): the text under it, or the nearest visible text. A focus
// past the selection's bounds (too many messages, or text that does not fit) is refused: the selection stays where
// it last fit, so what is highlighted is always what Ctrl+C copies.
void extend_message_text_selection(i32 x, i32 y) noexcept {
    const MessageStore* store = g_app.message_view.timeline.store;
    if (!g_app.account_ui || !store) return;
    const MessagePositionHit hit = renderer_message_text_drag_hit_test(g_app.renderer, x, y);
    const MessageTextSelectionRange previous = g_app.message_text_selection;
    if (!hit.valid ||
        !message_text_selection_extend(&g_app.message_text_selection, g_app.message_text_pointer_unit,
                                       g_app.account_ui->message_text, *store, hit.command_index, hit.byte_offset))
        return;
    if (!message_text_selection_note(&g_app.message_text_selection_text, g_app.message_text_selection,
                                     g_app.account_ui->message_text)) {
        g_app.message_text_selection = previous;
        message_text_selection_note(&g_app.message_text_selection_text, previous, g_app.account_ui->message_text);
        return;
    }
    if (!show_message_text_selection()) end_message_text_selection();
}

}

bool clear_message_text_selection(bool rebuild) noexcept {
    const bool shown = message_text_selection_nonempty(g_app.message_text_selection);
    const bool held = g_app.message_text_pointer_selection;
    g_app.message_text_pointer_selection = false;
    reset_value(&g_app.message_text_selection);
    message_text_selection_text_release(&g_app.message_text_selection_text);
    renderer_clear_message_text_selection(&g_app.renderer);
    if (held) application_release_capture();
    if (!rebuild || !shown || !g_app.account_ui) return true;
    const bool refreshed = refresh_account_text(true);
    const bool invalidated = !g_app.window || application_request_frame() != FALSE;
    return refreshed && invalidated;
}

bool begin_message_text_selection(const WindowEvent& event, bool double_click) noexcept {
    if (!g_app.account_ui || g_app.login.visible) return false;
    const i32 x = static_cast<short>(event.pointer.x), y = static_cast<short>(event.pointer.y);
    const MessagePositionHit hit = renderer_message_text_position_hit_test(g_app.renderer, x, y);
    if (!hit.valid) return false;
    const float scale = 96.0f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
    const u8 clicks = application_click_count(event, &g_app.message_scene, static_cast<float>(x) * scale,
                                              static_cast<float>(y) * scale, double_click);
    MessageTextSelectionRange range{};
    if (!message_text_selection_begin(&range, &g_app.message_text_pointer_unit, g_app.account_ui->message_text,
                                      hit.command_index, hit.byte_offset, clicks))
        return false;
    message_text_selection_text_release(&g_app.message_text_selection_text);
    g_app.message_text_selection = range;
    g_app.message_text_selection_channel = g_app.account_ui->active_channel_id;
    g_app.message_text_selection_x = x;
    g_app.message_text_selection_y = y;
    g_app.message_text_selection_tick_ms = clock_monotonic_milliseconds();
    g_app.message_text_pointer_selection = true;
    window_capture_pointer(g_app.window);
    if (message_text_selection_nonempty(range)) {
        show_message_text_selection();
    } else {
        renderer_clear_message_text_selection(&g_app.renderer);
        application_message_text_selection_presented();
    }
    return true;
}

void end_message_text_selection() noexcept {
    const bool held = g_app.message_text_pointer_selection;
    g_app.message_text_pointer_selection = false;
    if (held) application_release_capture();
}

bool handle_message_text_selection_drag(const WindowEvent& event) noexcept {
    if (!g_app.message_text_pointer_selection) return false;
    if (!input_held(event)) {
        end_message_text_selection();
        return true;
    }
    g_app.message_text_selection_x = static_cast<short>(event.pointer.x);
    g_app.message_text_selection_y = static_cast<short>(event.pointer.y);
    extend_message_text_selection(g_app.message_text_selection_x, g_app.message_text_selection_y);
    return true;
}

void application_message_text_selection_tick(u64 now_ms) noexcept {
    if (!g_app.message_text_pointer_selection || !g_app.account_ui || !g_app.message_scene.active) return;
    const u64 elapsed = now_ms > g_app.message_text_selection_tick_ms ? now_ms - g_app.message_text_selection_tick_ms : 0;
    g_app.message_text_selection_tick_ms = now_ms;
    const float scale = 96.0f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
    const float delta = message_text_selection_autoscroll(
        g_app.message_scene.viewport, static_cast<float>(g_app.message_text_selection_y) * scale, elapsed);
    if (delta == 0.0f) return;
    const i64 units = static_cast<i64>(ui_extent_units(delta < 0.0f ? -delta : delta));
    if (units != 0 && scroll_message_view_by(delta < 0.0f ? -units : units))
        extend_message_text_selection(g_app.message_text_selection_x, g_app.message_text_selection_y);
    application_request_frame();
}

void application_message_text_selection_presented() noexcept {
    if (!message_text_selection_active(g_app.message_text_selection)) return;
    // A selection belongs to its channel's timeline.
    if (!g_app.account_ui || g_app.account_ui->active_channel_id != g_app.message_text_selection_channel) {
        clear_message_text_selection(false);
        return;
    }
    // A message whose text no longer fits (an edit grew it) marks the kept text incomplete; the copy says so.
    message_text_selection_note(&g_app.message_text_selection_text, g_app.message_text_selection,
                                g_app.account_ui->message_text);
}

bool copy_message_text_selection() noexcept {
    const MessageStore* store = g_app.message_view.timeline.store;
    if (!g_app.account_ui || !store || !message_text_selection_nonempty(g_app.message_text_selection))
        return false;
    application_message_text_selection_presented();
    bool overflow = false;
    const Utf8View copied =
        message_text_selection_copy(&g_app.message_text_selection_text, g_app.message_text_selection, *store,
                                    g_app.message_view.timeline.rich_store, &g_app.message_scene, &overflow);
    if (overflow) {
        // Never a part of the selection: nothing is copied and the toast says so.
        log_write(LogLevel::warning, "ui", "message_text_selection_copy_overflow");
        application_toast_show(UiToastKind::failure, kToastCopyFailed);
        return true;
    }
    if (copied.bytes == 0) return false;
    if (!clipboard_write_utf8(copied))
        log_write(LogLevel::warning, "ui", "message_text_selection_copy_failed");
    return true;
}

bool refresh_popup_text() noexcept {
    // Popup hover and opening change a retained overlay, not the timeline.
    // Reconcile actual account changes without forcing message-row convergence
    // and then refresh only the renderer's retained interaction suffix.
    return refresh_account_text(false) &&
           (!g_app.renderer_ready || renderer_rebuild_content_text(&g_app.renderer, application_theme())) &&
           (!g_app.window || application_request_frame() != FALSE);
}

bool dismiss_popup() noexcept {
    const bool changed = popup_scene_close(&g_app.popup_scene);
    application_scoped_read_menu_clear();
    application_plugins_menu_dismissed();
    set_popup_owner(PopupOwnerKind::none);
    reset_value(&thread_menu_scope);
    reset_value(&creation_menu_scope);
    g_app.composer_autocomplete.count = 0;
    g_app.composer_autocomplete.kind = ComposerAutocompleteKind::none;
    // A dismissed '@' list stays closed until the draft changes again.
    g_app.composer_autocomplete.member_query_guild_id = 0;
    return !changed || refresh_popup_text();
}

bool open_reaction_picker(u64 message_id) noexcept {
    return g_app.popup_scene.active && open_reaction_picker(message_id, g_app.popup_scene.anchor);
}

// Add Reaction opens the shared emoji picker as a popout; it replaces the
// menu it may have been chosen from.
bool open_reaction_picker(u64 message_id, const UiRect& anchor) noexcept {
    if (!g_app.account_ui || message_id == 0 || (g_app.popup_scene.active && !dismiss_popup()))
        return false;
    return application_media_picker_open_reaction(message_id, anchor);
}

namespace interaction_detail {

bool retry_failed_message(u64 nonce) noexcept {
    if (!g_app.account_ui || nonce == 0) return false;
    const MessageRecord* record = application_message_record(nonce);
    if (!record || record->delivery != MessageDeliveryState::failed) return false;
    // A failed local command message re-executes its command instead.
    if (application_commands_retry(nonce)) return refresh_account_frame();
    const auto captcha = application_action_captcha_phase(ApplicationActionCaptchaKind::message_send, nonce);
    if (captcha == ApplicationActionCaptchaPhase::captured || captcha == ApplicationActionCaptchaPhase::failed)
        return application_action_captcha_verify(ApplicationActionCaptchaKind::message_send, nonce) &&
               refresh_account_text(true);
    if (captcha == ApplicationActionCaptchaPhase::waiting) return true;
    const MessageComposerControllerResult retried = message_composer_controller_retry(
        &g_app.account_ui->message_composer_controller, nonce, clock_monotonic_milliseconds());
    if (!retried.ok()) {
        if (retried.error == MessageComposerControllerError::reply_unavailable) {
            application_reply_menu_deleted(record->channel_id);
            return refresh_popup_text();
        }
        log_u64(LogLevel::error, "message", "message_retry_controller_error",
                static_cast<u64>(retried.error));
        return false;
    }
    const bool refreshed = refresh_account_text(true);
    const bool invalidated = !g_app.window || application_request_frame() != FALSE;
    // Presentation rebuilding is not allowed to suppress an already accepted
    // user retry. The retained request must reach the transport even if this
    // frame's text snapshot could not be refreshed.
    const bool pumped = pump_message_history();
    return refreshed && invalidated && pumped;
}

bool discard_failed_message(u64 nonce) noexcept {
    if (!g_app.account_ui || nonce == 0) return false;
    u64 armed_channel = 0;
    for (const auto& request : g_app.account_ui->message_composer_controller.requests)
        if (request.occupied && request.nonce == nonce && request.attachment_bytes)
            armed_channel = request.channel_id;
    const MessageComposerControllerResult discarded =
        message_composer_controller_discard_failed(&g_app.account_ui->message_composer_controller, nonce);
    if (!discarded.ok()) {
        log_u64(LogLevel::error, "message", "message_discard_controller_error",
                static_cast<u64>(discarded.error));
        return false;
    }
    if (armed_channel) application_composer_slowmode_clear(armed_channel);
    application_attachment_complete(nonce);
    return refresh_account_frame();
}

}

bool open_message_context_popup(u64 message_id, const UiRect& anchor) noexcept {
    return open_message_media_context_popup(message_id, anchor, {});
}

bool open_message_media_context_popup(u64 message_id, UiRect anchor, ConstSlice<PopupItem> media,
                                      const ApplicationPluginMenuExtra* plugin) noexcept {
    if (!g_app.account_ui || g_app.login.visible || message_id == 0) return false;
    const MessageRecord* record = application_message_record(message_id);
    if (!record) return false;
    const MessageRichRecord* rich =
        message_rich_store_find(g_app.account_ui->message_rich_store, message_id);
    const bool can_unread = unread_context_available(unread_source(UnreadContextKind::message, message_id),
                                                     UnreadContextKind::message, message_id);
    PopupItem plugin_items[kApplicationPluginMenuRows]{};
    const u32 plugin_count = application_plugins_menu_items(ApplicationPluginMenuSurface::message, record->id,
                                                            {plugin_items, kApplicationPluginMenuRows}, 0, plugin);
    const auto open = [&](ConstSlice<PopupItem> extra) noexcept {
        return message_context_controller_open(
            &g_app.message_context, &g_app.popup_scene, *record,
            application_message_edit_available(record->id), message_can_delete(*record),
            rich && rich->reaction_count != 0, &g_app.account_ui->reaction_preferences, anchor,
            application_viewport_dips(),
            record->author_id != 0 && record->author_id != g_app.account_ui->chat_state.self_user_id, extra,
            application_pinned_messages_can_pin(record->id),
            application_message_forward_available(record->id), can_unread,
            application_reply_request_deleted(record->channel_id, record->id),
            application_thread_creation_available(record->id), g_app.preferences.developer_mode,
            application_user_actions_message_extras(*record), media);
    };
    auto menu = open({plugin_items, plugin_count});
    if (!menu.ok() && plugin_count) {
        log_u64(LogLevel::warning, "plugins", "message_menu_open_failed_using_builtins",
                static_cast<u64>(menu.error));
        application_plugins_menu_dismissed();
        menu = open({});
    }
    if (!menu.ok()) return false;
    const auto* parent =
        chat_state_store_find_channel(g_app.account_ui->chat_state, record->channel_id);
    creation_menu_scope = {g_app.plugin_account_scope_serial,
                           g_app.account.status.profile_id,
                           g_app.account_ui->chat_state.self_user_id,
                           record->channel_id,
                           record->id,
                           record->revision,
                           static_cast<u16>(parent ? parent->generation : 0),
                           record->generation,
                           application_thread_creation_available(record->id)};
    set_popup_owner(PopupOwnerKind::message);
    if (!application_plugins_menu_bind()) return false;
    if (!unread_popup_capture(UnreadContextKind::message, message_id, can_unread,
                              static_cast<u32>(MessageContextAction::mark_unread)))
        return false;
    message_scene_focus_message(&g_app.message_scene, message_id);
    g_app.context_focus = &g_app.message_scene.widgets;
    return refresh_popup_text();
}

namespace {

// The link a message menu was opened on; its rows act on this semantic only
// while that same menu is showing.
struct LinkMenu {
    MessageTextHit hit;
    u32 opens;
    bool valid;
    PopupItem items[kMessageLinkMenuItems];
} link_menu;

}

// The official client merges a right-clicked link's Copy Link / Open Link group into the
// message menu (after the message sections, before Copy Message ID).
inline static bool open_message_link_context_popup(const MessageTextHit& hit, UiRect anchor) noexcept {
    if (!g_app.account_ui || !hit.valid || !hit.message_id ||
        (hit.kind != MessageMarkdownSemanticKind::link && hit.kind != MessageMarkdownSemanticKind::message_link))
        return false;
    const Utf8View url = message_text_presentation_hit_source(g_app.message_view.store,
                                                              &g_app.account_ui->message_rich_store, hit);
    link_menu.valid = false;
    // Generated rows (system messages, "Dismiss message") carry actions, not URLs.
    if (!message_markdown_url_valid(url)) return false;
    const Utf8View name = message_markdown_attachment_link(url);
    const bool chip = (hit.reserved & kMessageMarkdownAttachmentChip) && name.bytes;
    const u32 count = chip ? attachment_link_menu({link_menu.items, kMessageLinkMenuItems})
                           : message_link_menu(url, {link_menu.items, kMessageLinkMenuItems});
    // Plugins get the URL and the link's visible text (an autolink's is the URL).
    const ApplicationPluginMenuExtra plugin{PluginMenuKind::link, 0, 0, false, url, chip ? name : url};
    if (!count || !open_message_media_context_popup(hit.message_id, anchor, {link_menu.items, count}, &plugin))
        return false;
    link_menu.hit = hit;
    link_menu.opens = g_app.message_context.opens;
    link_menu.valid = true;
    return true;
}

namespace interaction_detail {

bool activate_message_link_action(u32 action) noexcept {
    if (!message_link_menu_action(action) || !link_menu.valid || !g_app.account_ui ||
        g_app.popup_owner_kind != PopupOwnerKind::message || !g_app.popup_scene.active ||
        !g_app.message_context.active || g_app.message_context.opens != link_menu.opens ||
        g_app.message_context.message_id != link_menu.hit.message_id)
        return false;
    const MessageTextHit hit = link_menu.hit;
    link_menu.valid = false;
    if (!dismiss_popup()) return false;
    // The source is re-read for the menu's message revision: an edited or
    // deleted message yields nothing.
    const Utf8View url = message_text_presentation_hit_source(g_app.message_view.store,
                                                              &g_app.account_ui->message_rich_store, hit);
    if (!url.bytes) return true;
    if (action == kMessageLinkActionCopy) {
        if (application_copy_content_attachment_link(hit)) return true;
        if (!application_copy_text(url, kToastLinkCopied, kToastLinkCopyFailed))
            log_write(LogLevel::warning, "message", "copy_link_failed");
        return true;
    }
    if (action == kMessageLinkActionCopyText) {
        if (const Utf8View name = message_markdown_attachment_link(url);
            name.bytes && !application_copy_text(name, kToastTextCopied, kToastCopyFailed))
            log_write(LogLevel::warning, "message", "copy_text_failed");
        return true;
    }
    return application_open_content_link(hit);
}

bool copy_message_link(u64 message_id) noexcept {
    const MessageRecord* record = g_app.account_ui ? application_message_record(message_id) : nullptr;
    const ChannelRecord* channel =
        record ? chat_state_store_find_channel(g_app.account_ui->chat_state, record->channel_id) : nullptr;
    char link[kMessageContextMaximumLinkBytes];
    const u32 bytes = record ? message_context_format_link(channel ? channel->guild_id : 0, record->channel_id,
                                                           record->id,
                                                           Slice<char>{link, kMessageContextMaximumLinkBytes})
                             : 0;
    return application_copy_text({link, bytes}, kToastLinkCopied, kToastLinkCopyFailed);
}

// Shift copies the "channel-message" form, as the official client does.
bool copy_message_id(u64 message_id, bool with_channel) noexcept {
    const MessageRecord* record = g_app.account_ui ? application_message_record(message_id) : nullptr;
    char id[41];
    u32 bytes = 0;
    if (record && with_channel) {
        bytes = message_context_format_snowflake(record->channel_id, Slice<char>{id, 20});
        if (bytes) id[bytes++] = '-';
    }
    const u32 message_bytes = message_context_format_snowflake(message_id, Slice<char>{id + bytes, 20});
    return application_copy_text({id, message_bytes ? bytes + message_bytes : 0}, kToastMessageIdCopied,
                                 kToastIdCopyFailed);
}

}
namespace {

bool begin_reply_from_action(u64 message_id, bool without_mention) noexcept {
    return begin_message_reply(message_id) &&
           (!without_mention || application_reply_draft_set(message_id, false)) && refresh_message_composer_ui();
}

}

u16 application_message_action_bar_capabilities(u64 message_id) noexcept {
    const MessageRecord* record = g_app.account_ui ? application_message_record(message_id) : nullptr;
    if (!record || record->delivery != MessageDeliveryState::authoritative) return 0;
    application_plugin_surfaces_hover(message_id);
    u16 capabilities = 0;
    const auto add = [&](bool condition, MessageActionBarCapability capability) noexcept {
        if (condition) capabilities = static_cast<u16>(capabilities | capability);
    };
    add(application_message_forward_available(message_id), message_action_bar_forward);
    add(application_message_edit_available(message_id), message_action_bar_edit);
    add(application_shift_down() && !g_app.popup_scene.active, message_action_bar_expanded);
    add(application_pinned_messages_can_pin(message_id), message_action_bar_pin);
    add(message_can_delete(*record), message_action_bar_delete);
    add(g_app.preferences.developer_mode, message_action_bar_copy_id);
    add(unread_context_available(unread_source(UnreadContextKind::message, message_id), UnreadContextKind::message,
                                 message_id),
        message_action_bar_mark_unread);
    return capabilities;
}

bool application_message_action_bar_modifiers_changed() noexcept {
    auto& bar = g_app.message_action_bar;
    if (!g_app.account_ui || kUiTouchShell || !bar.active || g_app.login.visible) return false;
    return !message_action_bar_reconfigure(&bar, g_app.message_scene, &g_app.account_ui->reaction_preferences,
                                           {application_message_action_bar_capabilities(bar.message_id)}) ||
           refresh_retained_projection();
}

bool application_message_action_bar_activate(const MessageActionBarHit& hit, bool shift) noexcept {
    const u64 id = hit.message_id;
    switch (hit.action) {
    case MessageActionBarAction::quick_reaction_0:
    case MessageActionBarAction::quick_reaction_1:
    case MessageActionBarAction::quick_reaction_2:
        if (queue_message_reaction_emoji(id, 0, hit.glyph, false) && !pump_message_history())
            log_write(LogLevel::error, "rest", "message_action_bar_reaction_pump_failed");
        return true;
    case MessageActionBarAction::copy_link:
        copy_message_link(id);
        return true;
    case MessageActionBarAction::copy_id:
        copy_message_id(id, shift);
        return true;
    case MessageActionBarAction::mark_unread:
        message_action_bar_close(&g_app.message_action_bar);
        if (unread_context_available(unread_source(UnreadContextKind::message, id), UnreadContextKind::message, id))
            application_read_state_mark_message_unread(id);
        return refresh_retained_projection();
    case MessageActionBarAction::retry:
        message_action_bar_close(&g_app.message_action_bar);
        return retry_failed_message(id);
    case MessageActionBarAction::plugin_0:
    case MessageActionBarAction::plugin_1:
        application_plugins_hover_activate(hit.catalog_index, id);
        return true;
    case MessageActionBarAction::none: return true;
    default: break;
    }
    message_action_bar_close(&g_app.message_action_bar);
    switch (hit.action) {
    case MessageActionBarAction::add_reaction: return open_reaction_picker(id, hit.rectangle);
    case MessageActionBarAction::reply: return begin_reply_from_action(id, shift);
    case MessageActionBarAction::edit: return begin_message_edit(id) && refresh_message_composer_ui();
    case MessageActionBarAction::forward: return application_message_forward_open(id);
    case MessageActionBarAction::more: return open_message_context_popup(id, hit.rectangle);
    case MessageActionBarAction::pin:
    case MessageActionBarAction::unpin:
        return !application_pinned_messages_can_pin(id) ||
               application_pinned_messages_action(id, hit.action == MessageActionBarAction::pin, !shift);
    case MessageActionBarAction::delete_message: {
        const MessageRecord* record = g_app.account_ui ? application_message_record(id) : nullptr;
        if (record && record->delivery == MessageDeliveryState::failed) return discard_failed_message(id);
        return application_message_delete_request(id, shift) || refresh_retained_projection();
    }
    default: return refresh_retained_projection();
    }
}

namespace interaction_detail {

bool open_reaction_viewer(u64 message_id) noexcept {
    if (!g_app.account_ui || g_app.login.visible || message_id == 0) return false;
    const MessageRecord* record = application_message_record(message_id);
    const MessageRichRecord* rich =
        record ? message_rich_store_find(g_app.account_ui->message_rich_store, message_id) : nullptr;
    const ChannelRecord* channel =
        record ? chat_state_store_find_channel(g_app.account_ui->chat_state, record->channel_id)
               : nullptr;
    if (!record || !rich || rich->reaction_count == 0) return false;
    if (!reaction_viewer_storage_materialize(&g_app.reaction_viewer_storage, &g_app.reaction_viewer,
                                             &g_app.reaction_viewer_controller)) {
        log_write(LogLevel::error, "reaction_viewer", "storage_failed");
        return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    application_reaction_viewer_touch();
#endif
    popup_scene_close(&g_app.popup_scene);
    set_popup_owner(PopupOwnerKind::none);
    g_app.composer_autocomplete.count = 0;
    g_app.composer_autocomplete.kind = ComposerAutocompleteKind::none;
    message_action_bar_close(&g_app.message_action_bar);
    const ReactionViewerControllerResult opened = reaction_viewer_controller_open(
        &g_app.reaction_viewer_controller, channel ? channel->guild_id : 0, record->channel_id, record->id,
        g_app.account_ui->message_rich_store, *rich, application_viewport_dips());
    if (!opened.ok()) {
        log_u64(LogLevel::error, "reaction_viewer", "open_error", static_cast<u64>(opened.error));
        return false;
    }
    message_scene_focus_message(&g_app.message_scene, message_id);
    const bool refreshed = refresh_account_frame();
    const bool pumped = pump_message_history();
    return refreshed && pumped;
}

}
namespace {

bool open_profile_context_popup(const UiRect& anchor) noexcept {
    const auto& profile = *g_app.profile;
    if (!profile.data.user_id || g_app.popup_scene.active || g_app.text_form) return true;
    return application_user_menu_open(profile.data.user_id, anchor, profile.data.guild_id, UserMenuSource::profile);
}

// A reaction chip opens the message menu with the reaction's emoji rows for
// plugins (the official client has no separate reaction menu). False: not on a reaction.
inline bool open_reaction_context_popup(const MessageSceneHit& hit, UiRect anchor) noexcept {
    const u32 index = message_scene_reaction_index(g_app.message_scene, hit);
    if (!g_app.account_ui || index == kMessageSceneNoReaction) return false;
    const auto* record = application_message_record(hit.message_id);
    const auto* rich = record ? message_rich_store_find(g_app.account_ui->message_rich_store, hit.message_id) : nullptr;
    if (!rich || rich->message_revision != record->revision || index >= rich->reaction_count) return false;
    const auto& reaction = rich->reactions[index];
    Utf8View name = message_rich_store_string(g_app.account_ui->message_rich_store, reaction.name);
    if (!name.bytes && reaction.emoji_id)
        if (const auto* emoji = chat_state_store_find_emoji(g_app.account_ui->chat_state, reaction.emoji_id))
            name = chat_state_store_emoji_name(*emoji);
    const ApplicationPluginMenuExtra plugin{PluginMenuKind::emoji, 0, reaction.emoji_id, (reaction.flags & 4) != 0, {}, name};
    return open_message_media_context_popup(hit.message_id, anchor, {}, &plugin);
}

#if defined(MAICORD_TOUCH_SHELL)
// A row's card in a channel's or conversation's sheet (captures 18 and 19) in the high four bits, its rank in the low
// four: Profile and Close DM; the conversation's pin and moves; the read and notification rows; the other rows (the
// thread's, the chat's, the group's, the user's); Edit channel; Copy user ID; the dangerous rows last.
u8 list_sheet_place(const PopupItem& item) noexcept {
    switch (item.action) {
    case static_cast<u32>(UserContextAction::profile): return 0x00;
    case popup_action_close_dm: return 0x01;
    case popup_action_private_accept_request: return 0x02;
    case popup_action_conversation_pin:
    case popup_action_conversation_unpin: return 0x10;
    case popup_action_conversation_move_up: return 0x11;
    case popup_action_conversation_move_down: return 0x12;
    case popup_action_mark_channel_read: return 0x20;
    case popup_action_mark_channel_unread:
    case popup_action_retry_channel_unread: return 0x21;
    case kNotificationMenuActionFirst:     // Mute
    case kNotificationMenuActionFirst + 1: // Unmute
        return 0x22;
    case kNotificationMenuActionFirst + 2: return 0x23; // Notification settings
    case popup_action_edit_channel: return 0x40;
    case static_cast<u32>(UserContextAction::copy_id): return 0x50;
    default: return item.flags & popup_item_danger ? 0x60 : 0x30;
    }
}
// A list sheet's header (popup_item_sheet_header): a server channel's icon and "#name", a conversation's avatar and
// "@username", a group's name beside a blank picture. The name lives in g_list_sheet_name while the sheet is open.
char g_list_sheet_name[256], g_list_sheet_acronym[32];
bool list_sheet_header(const ChannelRecord& channel, PopupItem* header) noexcept {
    const ChatStateStore& state = g_app.account_ui->chat_state;
    const UserStore& users = g_app.account_ui->user_store;
    TextWriter name{{g_list_sheet_name, sizeof(g_list_sheet_name)}};
    const u64 peer = channel.type == 1 ? private_channel_peer(state, channel.id) : 0;
    const UserRecord* user = peer ? user_store_find(users, peer) : nullptr;
    const GuildRecord* guild = channel.guild_id ? chat_state_store_find_guild(state, channel.guild_id) : nullptr;
    u16 flags = static_cast<u16>(popup_item_group_title | popup_item_guild_icon);
    Utf8View label{};
    if (user) {
        name.add("@");
        name.add(user_store_username(users, *user));
        label = {g_list_sheet_name, name.finish()};
        flags = static_cast<u16>(popup_item_group_title | popup_item_avatar);
    } else if (guild) {
        name.add("#");
        name.add(chat_state_store_channel_name(state, channel));
        label = {g_list_sheet_name, name.finish()};
    } else {
        label = private_channel_title(state, &users, channel, {g_list_sheet_name, sizeof(g_list_sheet_name)});
    }
    if (!label.bytes) return false;
    popup_item_set(header, label, 0, flags);
    if (guild && !user && !guild->icon_variant) {
        u32 characters = 0;
        header->detail = ui_guild_acronym(chat_state_store_guild_name(state, *guild),
                                          {g_list_sheet_acronym, sizeof(g_list_sheet_acronym)}, &characters);
    }
    header->media_id = user ? user->id : guild ? guild->id : channel.id;
    header->media_variant = user ? user_avatar_variant(user_store_avatar_hash(*user)) : guild ? guild->icon_variant : 0;
    return true;
}
// The glyph that leads a row of a list sheet (every row of Discord's cards has one), by action; a row that opens another
// sheet ends in its chevron, which a sheet draws from a flag, not from the trailing icon of the desktop menu. Rows with
// a glyph already keep it.
void list_sheet_icons(Slice<PopupItem> items, u32 count) noexcept {
    for (u32 index = 0; index < count; ++index) {
        PopupItem& item = items[index];
        UiIcon icon = UiIcon::count;
        switch (item.action) {
        case popup_action_mark_channel_read: icon = UiIcon::circle_check; break;
        case popup_action_mark_channel_unread:
        case popup_action_retry_channel_unread: icon = UiIcon::inbox; break;
        case popup_action_close_dm: icon = UiIcon::close; break;
        case popup_action_browse_threads: icon = UiIcon::thread; break;
        case kNotificationMenuActionFirst:     // Mute
        case kNotificationMenuActionFirst + 1: // Unmute
            icon = UiIcon::bell;
            break;
        case kNotificationMenuActionFirst + 2: icon = UiIcon::settings; break; // Notification settings
        default: break;
        }
        if (icon == UiIcon::count || (item.presentation.icon_plus_one && !item.presentation.trailing_icon))
            continue;
        if (item.presentation.trailing_icon) item.media_flags |= kPopupItemSheetChevron;
        item.presentation = ui_menu_row_presentation(icon, item.presentation.secondary_line);
    }
}
#endif

bool open_channel_context_popup(u64 channel_id, UiRect anchor) noexcept {
    if (!g_app.account_ui) return false;
    // A locked channel (Show hidden channels) explains itself instead of offering actions.
    if (application_hidden_channel_open(channel_id, anchor)) return true;
    const auto* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, channel_id);
    if (!channel || !channel_context_target_valid(g_app.account_ui->chat_state, channel_id))
        return dismiss_popup();
    if (channel->type == 4)
        return application_scoped_read_menu_open(ReadScopeKind::category, channel_id, anchor);
    const bool ordinary_unread = unread_context_available(
        unread_source(UnreadContextKind::channel, channel_id), UnreadContextKind::channel, channel_id);
    const bool can_retry_unread =
        unread_context_available(unread_source(UnreadContextKind::channel, channel_id, true),
                                 UnreadContextKind::channel, channel_id);
    const bool can_unread = ordinary_unread && !can_retry_unread;
    constexpr u32 native_capacity = 4 + 1 + 6 + 1 + 6 + 1 + kNotificationMenuItemCount + kUserContextMaximumItems;
#if defined(MAICORD_TOUCH_SHELL)
    // Room for a sheet's header before the rows (list_sheet_header).
    PopupItem slots[1 + native_capacity + kApplicationPluginMenuRows]{};
    PopupItem* items = slots + 1;
#else
    PopupItem items[native_capacity + kApplicationPluginMenuRows]{};
#endif
    const auto thread_view = application_thread_actions_view(channel_id);
    const auto thread_header = application_thread_header_projection(thread_view);
    const u32 ordinary = channel_context_policy_build(
        g_app.account_ui->chat_state, channel_id, popup_action_mark_channel_read, popup_action_close_dm,
        {items, 4}, popup_action_edit_channel, can_unread ? popup_action_mark_channel_unread : 0,
        can_retry_unread ? popup_action_retry_channel_unread : 0);
    const u32 thread_count = ui_thread_menu_build(thread_header, kApplicationThreadMenuActions,
                                                  {items + ordinary, native_capacity - ordinary});
    if (ordinary && thread_count) items[ordinary].flags |= popup_item_separator_before;
    u32 builtins = ordinary + thread_count;
    if (application_tabs_visible() && !application_tabs_contains(channel_id) &&
        application_channel_navigable(channel_id)) {
        popup_item_set(&items[builtins], utf8_literal("Open in new tab"), popup_action_tab_open, popup_item_enabled);
        items[builtins++].presentation = ui_menu_row_presentation(UiIcon::plus);
    }
    // Text in voice: a voice channel's chat opens without joining the call.
    constexpr u32 chat_read = channel_action_view | channel_action_read_history;
    if (channel_is_voice_chat(channel->type) && channel->guild_id && (channel->actions & chat_read) == chat_read) {
        popup_item_set(&items[builtins], utf8_literal("Open chat"), popup_action_open_voice_chat, popup_item_enabled);
        items[builtins++].presentation = ui_menu_row_presentation(UiIcon::direct_message);
    }
    const bool browse = application_thread_browser_available(channel_id);
    browser_menu_scope =
        browse ? ThreadBrowserMenuScope{g_app.plugin_account_scope_serial, g_app.account.status.profile_id,
                                        g_app.account_ui->chat_state.self_user_id, channel_id,
                                        channel->generation}
               : ThreadBrowserMenuScope{};
    if (browse)
        popup_item_set(&items[builtins++], utf8_literal("Browse threads"), popup_action_browse_threads,
                       popup_item_enabled);
    builtins += application_private_channel_menu_items(channel_id, {items + builtins, native_capacity - builtins});
    builtins += application_notification_menu_items(0, channel_id, {items + builtins, native_capacity - builtins});
    if (channel->type == 1)
        builtins += application_user_actions_private_channel_items(channel_id, {items + builtins, native_capacity - builtins});
    u32 count =
        builtins + application_plugins_menu_items(ApplicationPluginMenuSurface::channel, channel_id,
                                                  {items + builtins, kApplicationPluginMenuRows});
    if (!count) return dismiss_popup();
    if (!builtins) items[0].flags &= ~popup_item_separator_before;
#if defined(MAICORD_TOUCH_SHELL)
    // On a phone: the channel's or conversation's header over its rows in Discord's cards (captures 18, 19); the
    // plugin rows keep their order in a card of their own.
    if (popup_scene_sheet(g_app.popup_scene, PopupKind::context_menu)) {
        list_sheet_icons({items, builtins}, builtins);
        popup_items_sheet_cards({items, builtins}, builtins, list_sheet_place);
        if (builtins && count > builtins) items[builtins].flags |= popup_item_separator_before;
        if (list_sheet_header(*channel, &slots[0])) {
            items = slots;
            ++count;
            ++builtins;
        }
    }
#endif
    const UiPopupFeedback feedback{thread_header.status,
                                   ui_popup_feedback_style(ui_theme_metrics(application_theme().styles)),
                                   thread_header.status_error};
    const auto* footer = thread_count && feedback.text.bytes ? &feedback : nullptr;
    auto opened = popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, channel_id, {items, count},
                                   anchor, application_viewport_dips(),
                                   thread_count || count > builtins ? 240.0f : 184.0f, false, 0, 0,
                                   thread_count ? thread_view.ticket.publication_revision : 0, footer);
    if (!opened.ok() && count > builtins) {
        application_plugins_menu_dismissed();
        if (!builtins) return dismiss_popup();
        opened =
            popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, channel_id, {items, builtins},
                             anchor, application_viewport_dips(), thread_count ? 240.0f : 184.0f, false, 0,
                             0, thread_count ? thread_view.ticket.publication_revision : 0, footer);
    }
    if (!opened.ok()) return false;
    thread_menu_scope = {thread_view.ticket, thread_count != 0, false};
    set_popup_owner(channel->type == 1 ? PopupOwnerKind::private_channel : PopupOwnerKind::channel);
    shell_navigation_scene_focus_channel(&g_app.shell_navigation_scene, channel_id);
    g_app.context_focus = &g_app.shell_navigation_scene.widgets;
    if (!application_plugins_menu_bind()) return false;
    if (!unread_popup_capture(UnreadContextKind::channel, channel_id, can_unread || can_retry_unread,
                              can_retry_unread ? popup_action_retry_channel_unread
                                               : popup_action_mark_channel_unread))
        return false;
    return refresh_popup_text();
}

}

#if defined(MAICORD_TOUCH_SHELL)
bool application_channel_menu_open(u64 channel_id, UiRect anchor) noexcept {
    return open_channel_context_popup(channel_id, anchor);
}
#endif

bool application_thread_actions_menu_open(const ApplicationThreadActionTicket& ticket, UiRect anchor) noexcept {
    if (!g_app.account_ui || g_app.account_ui->active_channel_id != ticket.thread_id ||
        !application_thread_actions_current(ticket))
        return false;
    const auto host = application_thread_actions_view(ticket.thread_id);
    const auto view = application_thread_header_projection(host);
    PopupItem items[6]{};
    const u32 count = ui_thread_menu_build(view, kApplicationThreadMenuActions, {items, 6});
    if (!count) return false;
    const UiPopupFeedback feedback{view.status,
                                   ui_popup_feedback_style(ui_theme_metrics(application_theme().styles)),
                                   view.status_error};
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, ticket.thread_id, {items, count},
                          anchor, application_viewport_dips(), 240.f, false, 0, 0,
                          ticket.publication_revision, feedback.text.bytes ? &feedback : nullptr)
             .ok())
        return false;
    application_plugins_menu_dismissed();
    reset_value(&unread_popup);
    thread_menu_scope = {host.ticket, true, true};
    set_popup_owner(PopupOwnerKind::channel);
    g_app.context_focus = &g_app.shell_scene.widgets;
    return refresh_popup_text();
}

// `anchor` is in content DIPs, the strip's rectangle lifted by the title bar's height.
bool application_tab_menu_open(u32 index, const UiRect& anchor) noexcept {
    const u64 key = application_tabs_key(index);
    if (!key) return false;
    u32 before = 0, after = 0;
    for (u32 i = 0; i < application_tabs_count(); ++i)
        (i < index ? before : after) += i != index && application_tabs_key(i) != 0;
    PopupItem items[3]{};
    popup_item_set(&items[0], utf8_literal("Close"), popup_action_tab_close, popup_item_enabled);
    popup_item_set(&items[1], utf8_literal("Close other tabs"), popup_action_tab_close_others,
                   before + after ? popup_item_enabled : popup_item_none);
    popup_item_set(&items[2], utf8_literal("Close tabs to the right"), popup_action_tab_close_right,
                   after ? popup_item_enabled : popup_item_none);
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, key, {items, 3}, anchor,
                          application_viewport_dips(), 220.0f)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::tab);
    g_app.context_focus = &g_app.popup_scene.widgets;
    return refresh_popup_text();
}

bool application_tab_list_open(const UiRect& anchor) noexcept {
    PopupItem items[kUiTabCapacity]{};
    u32 count = 0;
    for (u32 i = 0; i < application_tabs_count(); ++i) {
        if (!application_tabs_key(i)) continue;
        popup_item_set(&items[count], application_tabs_label(i), popup_action_tab_first + i,
                       static_cast<u16>(popup_item_enabled | (application_tabs_active(i) ? popup_item_checked : 0)));
        items[count++].presentation = ui_menu_row_presentation(application_tabs_icon(i));
    }
    if (!count ||
        !popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, 1, {items, count}, anchor,
                          application_viewport_dips(), 260.0f)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::tab);
    g_app.context_focus = &g_app.popup_scene.widgets;
    return refresh_popup_text();
}

bool application_refresh_thread_actions_menu() noexcept {
    if (!thread_menu_scope.active || !g_app.popup_scene.active ||
        g_app.popup_owner_kind != PopupOwnerKind::channel ||
        g_app.popup_scene.owner_id != thread_menu_scope.ticket.thread_id)
        return true;
    if (!g_app.account_ui ||
        (thread_menu_scope.from_header
             ? g_app.account_ui->active_channel_id != thread_menu_scope.ticket.thread_id
             : !channel_context_row_current(g_app.account_ui->navigation_view, g_app.shell_navigation_scene,
                                            thread_menu_scope.ticket.thread_id)))
        return dismiss_popup();
    const auto host = application_thread_actions_view(thread_menu_scope.ticket.thread_id);
    if (!host.ticket.thread_id || host.ticket.account_scope != thread_menu_scope.ticket.account_scope ||
        host.ticket.account_instance != thread_menu_scope.ticket.account_instance ||
        host.ticket.profile_id != thread_menu_scope.ticket.profile_id ||
        host.ticket.self_user_id != thread_menu_scope.ticket.self_user_id ||
        host.ticket.channel_generation != thread_menu_scope.ticket.channel_generation)
        return dismiss_popup();
    if (host.ticket.channel_revision == thread_menu_scope.ticket.channel_revision &&
        host.ticket.publication_revision == thread_menu_scope.ticket.publication_revision &&
        host.ticket.serial == thread_menu_scope.ticket.serial)
        return true;
    const auto anchor = g_app.popup_scene.anchor;
    const bool from_header = thread_menu_scope.from_header;
    const auto selected_action = popup_scene_selected_action(g_app.popup_scene);
    g_app.popup_scene.content_update = true;
    const bool opened = from_header ? application_thread_actions_menu_open(host.ticket, anchor)
                                    : open_channel_context_popup(host.ticket.thread_id, anchor);
    g_app.popup_scene.content_update = false;
    if (!opened) return false;
    for (u32 i = 0; i < g_app.popup_scene.item_count; ++i)
        if (g_app.popup_scene.items[i].action == selected_action &&
            (g_app.popup_scene.items[i].flags & popup_item_enabled)) {
            bool changed = false;
            popup_scene_select_index(&g_app.popup_scene, i, &changed);
            break;
        }
    return refresh_popup_text();
}

namespace {

bool open_folder_context_popup(u64 row_id, UiRect anchor) noexcept {
    const auto* row = g_app.account_ui ? navigation_view_find_guild(g_app.account_ui->navigation_view, row_id) : nullptr;
    const u64 folder_id = row ? application_guild_folders_folder_id(*row) : 0;
    if (!folder_id) return dismiss_popup();
    PopupItem items[1];
    popup_item_set(&items[0], utf8_literal("Folder settings"), popup_action_folder_settings, popup_item_enabled);
    items[0].presentation = ui_menu_row_presentation(UiIcon::settings);
    const auto& metrics = ui_theme_metrics(application_theme().styles);
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, folder_id, {items, 1}, anchor,
                          application_viewport_dips(), 6 * metrics.menu_row_height + 2 * metrics.menu_padding)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::guild_folder);
    guild_rail_scene_focus_guild(&g_app.guild_rail_scene, row_id);
    g_app.context_focus = &g_app.guild_rail_scene.widgets;
    return refresh_popup_text();
}

}

void focus_context_at(float x, float y) noexcept {
    g_app.context_focus = nullptr;
    if (!g_app.account_ui || g_app.login.visible) return;
    const auto guild = guild_rail_scene_hit_test(g_app.guild_rail_scene, x, y);
    if (guild.id) {
        if (guild.selectable && guild_rail_scene_focus_guild(&g_app.guild_rail_scene, guild.id))
            g_app.context_focus = &g_app.guild_rail_scene.widgets;
        return;
    }
    const auto message = message_scene_hit_test(g_app.message_scene, x, y);
    if (message.message_id && message_scene_focus_message(&g_app.message_scene, message.message_id)) {
        g_app.context_focus = &g_app.message_scene.widgets;
        return;
    }
    const auto member = member_list_scene_hit_test(g_app.member_list_scene, x, y);
    if (member.user_id && member_list_scene_focus_user(&g_app.member_list_scene, member.user_id)) {
        g_app.context_focus = &g_app.member_list_scene.widgets;
        return;
    }
    const auto channel = shell_navigation_scene_hit_test(g_app.shell_navigation_scene, x, y);
    if (channel.selectable &&
        shell_navigation_scene_focus_channel(&g_app.shell_navigation_scene, channel.id))
        g_app.context_focus = &g_app.shell_navigation_scene.widgets;
}

bool open_focused_context_popup() noexcept {
    if (g_app.profile && g_app.profile->scene.active) {
        const UiRect card = g_app.profile->scene.rectangle;
        return !g_app.account_ui || g_app.login.visible ||
               open_profile_context_popup({card.right - 1.0f, card.top, card.right, card.top + 1.0f});
    }
    // A keyboard request must not escape an overlay or fall back to an older
    // focus retained by another content surface.
    if (!g_app.account_ui || g_app.login.visible || g_app.popup_scene.active ||
        g_app.reaction_viewer.active || !g_app.context_focus)
        return true;
    UiRect anchor{};
    if (!ui_widget_manager_context_anchor(*g_app.context_focus, &anchor)) {
        bool revealed = false;
        if (g_app.context_focus == &g_app.message_scene.widgets)
            revealed =
                message_scene_reveal_message(&g_app.message_scene, g_app.message_scene.focused_message_id);
        else if (g_app.context_focus == &g_app.member_list_scene.widgets)
            revealed = member_list_scene_reveal_user(&g_app.member_list_scene,
                                                     g_app.member_list_scene.focused_user_id);
        else if (g_app.context_focus == &g_app.shell_navigation_scene.widgets)
            revealed = shell_navigation_scene_reveal_channel(
                &g_app.shell_navigation_scene, g_app.account_ui->navigation_view,
                g_app.shell_navigation_scene.focused_channel_id);
        else if (g_app.context_focus == &g_app.guild_rail_scene.widgets)
            revealed =
                guild_rail_scene_reveal_guild(&g_app.guild_rail_scene, g_app.account_ui->navigation_view,
                                              g_app.guild_rail_scene.focused_guild_id);
        if (!revealed) return true;
        ui_scroll_host_cancel(&g_app.scroll_host);
        if (!refresh_account_frame()) return false;
        if (!g_app.context_focus || !ui_widget_manager_context_anchor(*g_app.context_focus, &anchor))
            return true;
    }
    const auto focused = g_app.context_focus->focused;
    if (g_app.context_focus == &g_app.guild_rail_scene.widgets && g_app.guild_rail_scene.active) {
        const auto* row = guild_rail_scene_resolve(g_app.guild_rail_scene, focused);
        if (row && row->view.folder_role == GuildFolderRole::header)
            return open_folder_context_popup(row->view.id, anchor);
        if (row && row->view.folder_role == GuildFolderRole::conversation)
            return open_channel_context_popup(row->view.id, anchor);
        return !row || application_scoped_read_menu_open(ReadScopeKind::guild, row->view.id, anchor);
    }
    if (g_app.context_focus == &g_app.message_composer_scene.widgets &&
        message_composer_scene_focused_control(g_app.message_composer_scene) ==
            MessageComposerControl::edit)
        return application_composer_edit_menu_open(anchor);
    if (g_app.context_focus == &g_app.message_scene.widgets && g_app.message_scene.active) {
        if (application_downloads_context_focused()) return true;
        const auto* row = message_scene_resolve(g_app.message_scene, focused);
        return !row || open_message_context_popup(row->message_id, anchor);
    }
    if (g_app.context_focus == &g_app.member_list_scene.widgets && g_app.member_list_scene.active) {
        const auto* row = member_list_scene_resolve(g_app.member_list_scene, focused);
        return !row || !row->user_id ||
               application_user_menu_open(row->user_id, anchor, 0, UserMenuSource::member_list);
    }
    if (g_app.context_focus == &g_app.shell_navigation_scene.widgets &&
        g_app.shell_navigation_scene.active) {
        const auto* row = shell_navigation_scene_resolve(g_app.shell_navigation_scene, focused);
        return !row || open_channel_context_popup(row->view.id, anchor);
    }
    return true;
}

bool open_context_popup(i32 client_x, i32 client_y) noexcept {
    if (!g_app.account_ui || g_app.login.visible) return false;
    const float scale = 96.0f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
    const float x = static_cast<float>(client_x) * scale;
    const float y = static_cast<float>(client_y) * scale;
    const UiRect anchor{x, y, x + 1.0f, y + 1.0f};
    if (g_app.profile && g_app.profile->scene.active)
        return !ui_rect_contains(g_app.profile->scene.rectangle, x, y) || open_profile_context_popup(anchor);
    if (message_composer_scene_hit_test(g_app.message_composer_scene, x, y) == MessageComposerControl::edit) {
        u32 offset = 0; // the word under the pointer selects spelling suggestions
        return application_composer_edit_menu_open(
            anchor, renderer_message_composer_edit_hit_test(g_app.renderer, client_x, client_y, &offset)
                        ? offset
                        : kComposerEditMenuAtCaret);
    }
#if defined(MAICORD_TOUCH_SHELL)
    // A long press on the composer's '+' on a touch screen opens its shortcuts over it, as in Discord's app.
    if (const auto* plus =
            message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::add_attachment);
        kUiTouchShell && plus && message_composer_scene_control_visible(g_app.message_composer_scene,
                                                                        MessageComposerControl::add_attachment) &&
        message_composer_scene_hit_test(g_app.message_composer_scene, x, y) == MessageComposerControl::add_attachment)
        return application_attachment_shortcuts(plus->rectangle);
#endif
    if (application_downloads_context_at(x, y)) return true;
    const auto author = application_message_profile_hit_test(x, y);
    if (author.user_id)
        return application_user_menu_open(author.user_id, anchor, 0, UserMenuSource::message);
    if (open_message_link_context_popup(renderer_content_hit_test(g_app.renderer, client_x, client_y), anchor))
        return true;
    const auto message = message_scene_hit_test(g_app.message_scene, x, y);
    if (message.message_id)
        return open_reaction_context_popup(message, anchor) || open_message_context_popup(message.message_id, anchor);
    const auto member = member_list_scene_hit_test(g_app.member_list_scene, x, y);
    if (member.user_id)
        return application_user_menu_open(member.user_id, anchor, 0, UserMenuSource::member_list);
    if (application_voice_context_at(x, y, anchor)) return true;
    // The server header takes the server's context menu, as in the official client.
    if (const auto* header = ui_widget_manager_resolve(
            g_app.shell_scene.widgets, ui_widget_manager_hit_test(g_app.shell_scene.widgets, x, y));
        header && header->id == static_cast<u32>(UiSemantic::guild_menu) + 1u) {
        const auto& state = g_app.account_ui->chat_state;
        return state.home_selected || !state.selected_guild_id ||
               application_scoped_read_menu_open(ReadScopeKind::guild, state.selected_guild_id, anchor);
    }
    const auto navigation = renderer_navigation_hit_test(g_app.renderer, client_x, client_y);
    if (navigation.kind == RendererNavigationHitKind::guild && guild_folder_row_id(navigation.id))
        return open_folder_context_popup(navigation.id, anchor);
#if defined(MAICORD_TOUCH_SHELL)
    // A phone's long press on a server in the rail opens Discord's popout card beside it.
    if (navigation.kind == RendererNavigationHitKind::guild && g_app.popup_scene.sheets)
        return application_guild_menu_card_open(navigation.id, x, y) ||
               application_scoped_read_menu_open(ReadScopeKind::guild, navigation.id, anchor);
#endif
    if (navigation.kind == RendererNavigationHitKind::guild)
        return application_scoped_read_menu_open(ReadScopeKind::guild, navigation.id, anchor);
    const auto* channel =
        navigation.kind == RendererNavigationHitKind::channel
            ? chat_state_store_find_channel(g_app.account_ui->chat_state, navigation.id)
            : nullptr;
    if (channel) return open_channel_context_popup(channel->id, anchor);
    return dismiss_popup();
}

}
