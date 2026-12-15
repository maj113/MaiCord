#include "shortcuts.hpp"
#include "state.hpp"
#include "window_events.hpp"
#include "window_state.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/composer/attachments.hpp"
#include "../chat/composer/composer.hpp"
#include "../chat/composer/text_input.hpp"
#include "content_input.hpp"
#include "tabs.hpp"
#include "cursor.hpp"
#include "../media/downloads.hpp"
#include "../chat/inbox.hpp"
#include "../settings/keybinds_settings.hpp"
#include "../media/picker.hpp"
#include "../chat/messages/edit.hpp"
#include "../chat/messages/forward.hpp"
#include "../chat/messages/interaction.hpp"
#include "../chat/messages/pinned_messages.hpp"
#include "../plugins/plugins.hpp"
#include "quick_switcher.hpp"
#include "../chat/search/search.hpp"
#include "../settings/settings.hpp"
#include "../settings/streamer_mode.hpp"
#include "input.hpp"
#include "../voice/voice.hpp"
#include "../voice/settings.hpp"
#include "maicord/core/intrinsics.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/ui/core/cursor.hpp"
#include "maicord/ui/shell/shortcuts_scene.hpp"
#include "../account/account_ui_runtime.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/platform/window/global_keys.hpp"
#include "maicord/app/shell/background_keybinds.hpp"
#include "maicord/ui/media/picker.hpp"

namespace maicord::app_detail {
namespace {
constexpr u32 kKeyBytes = 24, kQueryBytes = 64;
struct Overlay {
    UiShortcutsScene scene;
    UiShortcutsContent content;
    UiShortcutsRow rows[kUiShortcutsMaximumRows];
    ShortcutListingRow listing[kUiShortcutsMaximumRows];
    char keys[kUiShortcutsMaximumRows][2][kKeyBytes];
    char query[kQueryBytes];
    u32 query_bytes, held_key;
    bool active;
};
Overlay overlay{};
BackgroundKeybinds global{};
// global_buttons_watch is set: the background keybinds are sampled and one of them uses a mouse button.
bool buttons_watched;
// The mouse button whose press ran a custom keybind in the window, until its release.
u32 held_button;

bool focused_message(u64* id) noexcept {
    const u64 message = g_app.message_scene.focused_message_id;
    if (g_app.context_focus != &g_app.message_scene.widgets || !message || !g_app.keyboard_focus_visible)
        return false;
    if (id) *id = message;
    return true;
}
bool in_call() noexcept {
    if (!g_app.account_ui) return false;
    const auto& session = g_app.account_ui->voice_session;
    return session.channel_id && session.phase != VoiceSetupPhase::idle;
}
bool run_custom(CustomKeybindAction action) noexcept {
    switch (action) {
    case CustomKeybindAction::toggle_mute: return application_voice_toggle_mute();
    case CustomKeybindAction::toggle_deafen: return application_voice_toggle_deafen();
    case CustomKeybindAction::toggle_streamer_mode: return application_streamer_mode_toggle();
    default: return false; // Push to talk is held by the capture thread.
    }
}
// Overlay content from the registry listing and the current query.
// A second chord with the first one's modifiers shows only its key
// ("Ctrl Alt ↑ / ↓"), as the official client lists previous/next pairs.
inline u32 chord_keys(const ShortcutChord chord, bool key_only, u32 row, u32 slot, Utf8View* keys) noexcept {
    if (!chord.key) return 0;
    u32 count = 0;
    // Ctrl, Alt, Shift: the bits in display order.
    for (u8 modifier = shortcut_ctrl; modifier <= shortcut_shift; modifier <<= 1)
        if ((chord.modifiers & modifier) && !key_only) keys[count++] = shortcut_modifier_label(modifier);
    char* text = overlay.keys[row][slot];
    keys[count++] = {text, shortcut_key_label(chord.key, {text, kKeyBytes})};
    return count;
}
void project() noexcept {
    const u32 listed = shortcut_listing({overlay.query, overlay.query_bytes}, {overlay.listing, kUiShortcutsMaximumRows});
    for (u32 i = 0; i < listed; ++i) {
        const auto& source = overlay.listing[i];
        auto& row = overlay.rows[i];
        reset_value(&row);
        row.label = source.label;
        row.header = source.header;
        const bool shared = source.chords[0].key && source.chords[1].modifiers &&
                            source.chords[1].modifiers == source.chords[0].modifiers;
        for (u32 chord = 0; chord < 2 && !source.header; ++chord)
            row.key_counts[chord] =
                static_cast<u8>(chord_keys(source.chords[chord], chord == 1 && shared, i, chord, row.keys[chord]));
    }
    overlay.content.title = utf8_literal("Keyboard shortcuts");
    overlay.content.placeholder = utf8_literal("Search shortcuts");
    overlay.content.empty = utf8_literal("No matching shortcuts.");
    overlay.content.query = {overlay.query, overlay.query_bytes};
    overlay.content.rows = {overlay.rows, listed};
    ++overlay.content.revision;
}
bool append_query(u32 character) noexcept {
    if (character < 0x20 || character == 0x7f || (character >= 0xd800 && character <= 0xdfff) || character > 0xffff)
        return false;
    char encoded[4];
    const u32 bytes = utf8_encode(character, encoded);
    if (overlay.query_bytes + bytes > kQueryBytes) return false;
    copy_bytes(overlay.query + overlay.query_bytes, encoded, bytes);
    overlay.query_bytes += bytes;
    return true;
}
bool pop_query() noexcept {
    if (!overlay.query_bytes) return false;
    do
        --overlay.query_bytes;
    while (overlay.query_bytes && (static_cast<u8>(overlay.query[overlay.query_bytes]) & 0xc0) == 0x80);
    return true;
}
void refresh() noexcept {
    project();
    application_shortcuts_overlay_synchronize();
    application_repaint();
}
void close_overlay() noexcept {
    if (!overlay.active) return;
    overlay.active = false;
    overlay.query_bytes = 0;
    overlay.scene.active = false;
    g_app.renderer.shortcuts_scene = nullptr;
    application_repaint();
}
inline bool open_overlay() noexcept {
    if (overlay.active || !g_app.account_ui || g_app.login.visible) return overlay.active;
    if (g_app.popup_scene.active) dismiss_popup();
    overlay.active = true;
    overlay.query_bytes = 0;
    overlay.scene.scroll = 0;
    refresh();
    return true;
}
}

ShortcutContext application_shortcut_context() noexcept {
    ShortcutContext context{ShortcutFocus::content, false};
    const auto& composer = g_app.message_composer;
    if (application_search_edit_focused() || application_media_picker_edit_focused() ||
        application_quick_switcher_edit_focused())
        context.focus = ShortcutFocus::text;
    else if (composer.focused &&
             (!g_app.context_focus || g_app.context_focus == &g_app.message_composer_scene.widgets))
        context.focus = ShortcutFocus::composer;
    else if (focused_message(nullptr)) context.focus = ShortcutFocus::message;
    context.composer_empty = composer.bytes == 0 && !g_app.message_edit.editor_active &&
                             !application_composer_text_input_composing();
    return context;
}

ShortcutAction application_shortcut_action(u32 key) noexcept {
    if constexpr (kUiTouchShell)
        return ShortcutAction::none;
    return shortcut_first(application_shortcut_context(), shortcut_chord_from_keyboard(key));
}

static bool run_shortcut(ShortcutAction action, bool repeated) noexcept {
    using A = ShortcutAction;
    const auto navigation = navigation_shortcut(action);
    if (navigation.mode != NavigationMode::none) return handle_navigation_shortcut(navigation);
    // Owners that see keys before the content route match their chords through
    // the registry themselves: the quick switcher, search, downloads and
    // settings (they also close or refocus their own surfaces). The Escape
    // steps run in the content route, ordered with link cancellation.
    switch (action) {
    case A::none:
    case A::quick_switcher:
    case A::search:
    case A::downloads:
    case A::open_settings:
    case A::mark_server_read:
    case A::mark_channel_read: return false;
    default: break;
    }
    // Title bar tabs: cycling repeats, the rest act once; false while the strip is hidden, so the key falls through.
    if (action >= A::tab_next && action <= A::tab_last) return application_tabs_shortcut(action, repeated);
    u64 message = 0;
    if (repeated) return true;
    switch (action) {
    case A::toggle_pins:
        return application_pinned_messages_available() && application_pinned_messages_toggle();
    case A::toggle_inbox: return application_inbox_available() && application_inbox_toggle();
    case A::toggle_members:
        // Ctrl+U: the recipient's profile in a one-to-one DM, as in the official client.
        if (g_app.shell_scene.side_panel_profile)
            return g_app.shell_scene.side_panel_unavailable ||
                   application_preferences_dm_profile_visibility(!g_app.preferences.dm_profile_visible);
        return application_preferences_member_visibility(!g_app.member_pane_visible);
    case A::emoji_picker: return application_media_picker_open(UiMediaPickerKind::emoji);
    case A::gif_picker: return application_media_picker_open(UiMediaPickerKind::gif);
    case A::sticker_picker: return application_media_picker_open(UiMediaPickerKind::sticker);
    case A::upload_file: return application_pick_attachments();
    case A::edit_last_message: {
        // An empty composer edits your newest message, as in the official client.
        const u64 latest = application_message_edit_latest_own();
        return latest && begin_message_edit(latest) && refresh_message_composer_ui();
    }
    case A::message_reply:
        return focused_message(&message) && begin_message_reply(message) && refresh_message_composer_ui();
    case A::message_edit:
        return focused_message(&message) && begin_message_edit(message) && refresh_message_composer_ui();
    case A::message_forward: return focused_message(&message) && application_message_forward_open(message);
    case A::message_react: {
        UiRect anchor{};
        return focused_message(&message) && ui_widget_manager_context_anchor(g_app.message_scene.widgets, &anchor) &&
               open_reaction_picker(message, anchor);
    }
    case A::save_attachment: return focused_message(nullptr) && application_downloads_save_focused();
    case A::toggle_mute: return application_voice_toggle_mute();
    case A::toggle_deafen: return application_voice_toggle_deafen();
    case A::shortcuts_help: return open_overlay();
    default: return false;
    }
}

bool handle_shortcut_key(u32 key, bool repeated) noexcept {
    if constexpr (kUiTouchShell)
        return false;
    if (!g_app.account_ui || g_app.login.visible || shortcut_key_is_modifier(key)) return false;
    const auto chord = shortcut_chord_from_keyboard(key);
    if (!chord.key) return false;
    ShortcutAction candidates[4];
    const u32 count = shortcut_resolve(application_shortcut_context(), chord, {candidates, 4});
    for (u32 i = 0; i < count; ++i)
        if (run_shortcut(candidates[i], repeated)) return true;
    return false;
}

bool application_custom_keybind_input(UiInputKind kind, u32 code, bool repeated) noexcept {
    if ((kind != UiInputKind::key_down && kind != UiInputKind::system_key_down) || !g_app.account_ui ||
        g_app.login.visible || shortcut_key_is_modifier(code) || application_keybinds_settings_recording() ||
        application_voice_settings_recording())
        return false;
    const auto& custom = application_custom_keybinds();
    const u32 index = custom.count ? custom_keybinds_find(custom, shortcut_chord_from_keyboard(code)) : kCustomKeybindMaximum;
    // Plugin chords never match a custom keybind; they apply only outside overlays.
    if (index >= kCustomKeybindMaximum) return application_plugins_keybind_input(kind, code, repeated);
    if (!repeated) run_custom(custom.items[index].action);
    return true;
}

bool application_custom_keybind_button(const WindowEvent& event) noexcept {
    if constexpr (kUiTouchShell)
        return false;
    if (event.type != EventType::pointer_down && event.type != EventType::pointer_up) return false;
    const u32 code = event.button == static_cast<u8>(PointerButton::middle)    ? key::mbutton
                     : event.button == static_cast<u8>(PointerButton::back)    ? key::xbutton1
                     : event.button == static_cast<u8>(PointerButton::forward) ? key::xbutton2
                                                                               : 0u;
    if (!code) return false;
    if (event.type == EventType::pointer_up) {
        if (code != held_button) return false;
        held_button = 0;
        return true;
    }
    if (!g_app.account_ui || g_app.login.visible || application_keybinds_settings_recording() ||
        application_voice_settings_recording())
        return false;
    const auto& custom = application_custom_keybinds();
    const u32 index = custom_keybinds_find(custom, shortcut_chord_from_keyboard(code));
    if (index >= kCustomKeybindMaximum) return false;
    held_button = code;
    run_custom(custom.items[index].action);
    return true;
}

bool application_shortcuts_pump() noexcept {
    const auto& keybinds = application_custom_keybinds();
    const bool active = g_app.window && !application_window_foreground() && keybinds.count && in_call();
    // The watch starts before the first sample, which only records the keys: a key that changes after that sample
    // wakes the loop for the next one.
    if (active != global.armed && !global_keys_watch(g_app.window, active))
        log_write(LogLevel::warning, "keybinds", active ? "key_watch_failed" : "key_unwatch_failed");
    bool buttons = false;
    for (u32 i = 0; active && !buttons && i < keybinds.count; ++i)
        buttons = shortcut_key_is_button(keybinds.items[i].chord.key);
    if (buttons != buttons_watched && !global_buttons_watch(g_app.window, buttons))
        log_write(LogLevel::warning, "keybinds", buttons ? "button_watch_failed" : "button_unwatch_failed");
    buttons_watched = buttons;
    const u32 fired = background_keybinds_sample(
        &global, keybinds, application_custom_keybinds_revision(), active,
        [](Key key) noexcept { return shortcut_key_is_button(key) ? global_button_down(key) : global_key_down(key); });
    // The sample sets bits only below keybinds.count.
    for (u32 bits = fired; bits; bits &= bits - 1) run_custom(keybinds.items[lowest_set_bit(bits)].action);
    return fired != 0;
}

bool application_shortcuts_overlay_active() noexcept { return !kUiTouchShell && overlay.active; }
void application_shortcuts_overlay_release() noexcept {
    overlay.active = false;
    overlay.held_key = 0;
    g_app.renderer.shortcuts_scene = nullptr;
    ui_shortcuts_scene_release(&overlay.scene);
}
void application_shortcuts_overlay_synchronize() noexcept {
    if constexpr (kUiTouchShell)
        return;
    if (!overlay.active) g_app.renderer.shortcuts_scene = nullptr;
    else if (!g_app.account_ui || g_app.login.visible ||
             !ui_shortcuts_scene_update(&overlay.scene, &overlay.content, application_viewport_dips()))
        close_overlay();
    else g_app.renderer.shortcuts_scene = &overlay.scene;
}

bool application_shortcuts_overlay_input(UiInputKind kind, u32 code, bool repeated) noexcept {
    if constexpr (kUiTouchShell)
        return false;
    // The key that opened or closed the overlay keeps its character and release.
    if (overlay.held_key) {
        if (kind == UiInputKind::key_up && code == overlay.held_key) {
            overlay.held_key = 0;
            return true;
        }
        if (kind == UiInputKind::character || kind == UiInputKind::system_character ||
            ((kind == UiInputKind::key_down || kind == UiInputKind::system_key_down) && code == overlay.held_key &&
             repeated))
            return true;
        overlay.held_key = 0;
    }
    if (!overlay.active) return false;
    if (kind == UiInputKind::character) {
        if (append_query(code)) refresh();
        return true;
    }
    if (kind != UiInputKind::key_down && kind != UiInputKind::system_key_down) return true;
    if (kind == UiInputKind::system_key_down && code == key::f4) return false;
    const auto chord = shortcut_chord_from_keyboard(code);
    if ((code == key::escape && !chord.modifiers) || shortcut_matches(ShortcutAction::shortcuts_help, chord)) {
        if (!repeated) {
            overlay.held_key = code;
            if (code == key::escape && overlay.query_bytes) {
                overlay.query_bytes = 0;
                refresh();
            } else close_overlay();
        }
        return true;
    }
    float delta = 0;
    switch (code) {
    case key::backspace:
        if (pop_query()) refresh();
        return true;
    case key::up: delta = -40; break;
    case key::down: delta = 40; break;
    case key::page_up: delta = -ui_rect_height(overlay.scene.body) * .8f; break;
    case key::page_down: delta = ui_rect_height(overlay.scene.body) * .8f; break;
    case key::home: delta = -overlay.scene.content_height; break;
    case key::end: delta = overlay.scene.content_height; break;
    default: return true;
    }
    if (ui_shortcuts_scene_scroll(&overlay.scene, delta)) application_repaint();
    return true;
}

bool application_shortcuts_overlay_window_event(const WindowEvent& event) noexcept {
    if constexpr (kUiTouchShell)
        return false;
    if (!overlay.active || !ui_shortcuts_scene_current(overlay.scene)) return false;
    if (input_vertical_wheel(event)) {
        if (ui_shortcuts_scene_scroll(&overlay.scene, -static_cast<float>(event.wheel.dy120) / 120.0f * 80))
            application_repaint();
        return true;
    }
    if (event.type == EventType::pointer_move) {
        bool changed = false;
        ui_shortcuts_scene_set_hover(&overlay.scene, client_dip_x(event), client_dip_y(event), &changed);
        if (changed) application_repaint();
        return true;
    }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        UiPoint point{};
        if (!client_cursor_dip(event, &point)) return false;
        application_set_cursor(ui_action_cursor(ui_shortcuts_scene_hit_test(overlay.scene, point.x, point.y) ==
                                                UiShortcutsTarget::close));
        return true;
    }
    if (input_down(event)) {
        if (ui_shortcuts_scene_hit_test(overlay.scene, client_dip_x(event), client_dip_y(event)) ==
            UiShortcutsTarget::close)
            close_overlay();
        return true;
    }
    // The other releases, the other buttons' presses and releases, tilts and the context menu are swallowed.
    return input_release(event) || input_other_button(event) || input_horizontal_wheel(event) ||
           event.type == EventType::context_menu;
}
}
