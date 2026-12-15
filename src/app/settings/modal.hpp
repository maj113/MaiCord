#pragma once
#include "../shell/owner.hpp"
#include "layer.hpp"
#include "maicord/ui/shell/page_registry.hpp"

namespace maicord::app_detail {

// The scene, input layer and page registry every settings modal starts with. A modal's owner derives
// from it and the functions below carry the open/close/release sequence all of them share; the owner
// keeps its values, models and page projection.
struct SettingsModal {
    UiSettingsScene scene;
    SettingsLayer layer;
    UiPageRegistry registry;
#if defined(MAICORD_TOUCH_SHELL)
    // A dialog that pushes pages of its own as a section: the stack's pane its page lies in (root: the one in front).
    UiTouchPage pane;
#endif
};
struct SettingsDialog : SettingsModal {
    UiPage page;
    UiSettingsPageContent content;
};

// The owners that settings_modal_allocate made and settings_modal_free did not free yet. Each modal's owner
// pointer is set only by the allocation and cleared only by the free, so zero means that no modal is active.
inline u32 g_settings_modal_owners;

// Allocates a modal's owner with its layer bound to `hooks`; null when the system refuses.
template <typename Owner>
[[nodiscard]] inline Owner* settings_modal_allocate(const SettingsLayerHooks& hooks) noexcept {
    auto* owner = owner_allocate<Owner>();
    if (owner) {
        owner->layer.scene = &owner->scene;
        owner->layer.hooks = &hooks;
        ++g_settings_modal_owners;
    }
    return owner;
}
// Ends the playing dialog exit now (null: whichever dialog exits; otherwise only that one): see
// settings_modal_close.
void settings_modal_finish_exit(const SettingsModal* modal = nullptr) noexcept;
// Ends a pending exit of `owner`'s dialog, then releases the scene and frees the owner (the caller releases its
// own resources first).
template <typename Owner>
inline void settings_modal_free(Owner*& owner) noexcept {
    settings_modal_finish_exit(owner);
    ui_settings_scene_release(&owner->scene);
    owner_release(owner);
    --g_settings_modal_owners;
}

// Layer hooks that forward to a modal's own functions (the layer's `close` hook, which closes with focus
// restored, and its predicate/repaint hooks) or answer for a modal without text editors.
template <void (*Close)(bool) noexcept>
void settings_hook_close(SettingsLayer*) noexcept { Close(true); }
template <bool (*Call)() noexcept>
bool settings_hook(SettingsLayer*) noexcept { return Call(); }
inline void settings_hook_ignore_choice(SettingsLayer*, u32) noexcept {}
inline bool settings_hook_edited_none(SettingsLayer*, u64) noexcept { return false; }
inline SettingsLayerEditor settings_hook_editor_none(SettingsLayer*, u64) noexcept { return {}; }
inline bool settings_hook_not_editable(SettingsLayer*) noexcept { return false; }

// The text-editor plumbing of a modal whose owner (the pointer variable `*Slot`) has `layer`, `lifetime`
// and `models[]`, `bindings[]` and `editors[]` indexed by editor; `Editable` is the owner's own test of
// whether editors take input (it must itself refuse a null owner).
template <auto* Slot, bool (*Editable)() noexcept>
struct SettingsEditors {
    // Ready callback of a bound editor: the modal takes input, the binding is current and `model` has the focus.
    static bool ready(void* model, u64 identity) noexcept {
        auto& o = **Slot;
        return Editable() && o.lifetime == identity && settings_layer_editor(&o.layer).model == model;
    }
    // Shows the first `bytes` bytes of editor `index`'s borrowed storage with the caret at the end and rebinds it.
    static void load(u32 index, u32 bytes, u32 limit, bool multiline) noexcept {
        auto& o = **Slot;
        auto& model = o.models[index];
        message_composer_refresh_borrowed(&model, bytes);
        message_composer_set_selection(&model, bytes, bytes);
        bounded_edit_bind(&o.bindings[index], &model, limit, multiline, o.lifetime, ready, &model);
    }
    static const UiSettingsEditor* view(u32 index, u64 control, const Utf8View& placeholder, bool enabled) noexcept {
        auto& o = **Slot;
        o.editors[index] = settings_layer_editor_view(&o.layer, control, o.models[index], placeholder, enabled);
        return &o.editors[index];
    }
};

// Closes the surfaces a settings modal replaces; call before the owner's state changes.
void settings_modal_yield() noexcept;
// Takes input from the composer and popups: ends text input, dismisses the popup, cancels scrolling.
void settings_modal_take_input() noexcept;
// Opens a one-page dialog titled `title`: resets the layer, registers `page` and takes input from the
// composer. False when the registry refuses (the caller returns false).
[[nodiscard]] bool settings_dialog_begin(SettingsDialog& dialog, UiPageKey page, Utf8View title) noexcept;
void settings_modal_bind(SettingsModal& modal) noexcept;
// Makes the prepared modal visible: sets `focus` (a control id; zero none) on the scene and, with
// `focus_layer`, on the input layer; updates the scene, builds its page with `project`, binds it to the
// renderer and plays the entrance. False leaves the caller to close it; the caller then builds the text.
[[nodiscard]] bool settings_dialog_show(SettingsDialog& dialog, UiPageKey page, u64 focus, bool focus_layer,
                                        bool (*project)() noexcept) noexcept;
// The first half of closing: ends text input, the choice popup and pointer capture.
void settings_modal_suspend(SettingsModal& modal) noexcept;
void settings_modal_unbind(SettingsModal& modal) noexcept;
// Gives the shell the focus back (when `restore_focus`) and its attachment drop target.
void settings_modal_restore_focus(bool restore_focus) noexcept;
void settings_modal_repaint_shell() noexcept;
// The usual end of a close: unbind, restore focus, repaint the shell, at once.
void settings_modal_leave(SettingsModal& modal, bool restore_focus) noexcept;
// The close a dialog plays: the same as settings_modal_leave, except that a shown dialog's scene stays bound
// while it fades and shrinks on the modal exit spring (kUiMotionModalExit) and is unbound when the exit ends,
// at the next settings modal opening, on input, or when its owner is freed. The focus returns at once. Reduced
// motion, a hidden window or a scene that is not the shown dialog leaves at once. The owner must keep the state
// its page shows until then; its scene stays active meanwhile.
void settings_modal_close(SettingsModal& modal, bool restore_focus) noexcept;
void settings_modal_exit_synchronize(u64 now_ms) noexcept;
// The projection a repaint presents: false when `projected` failed; otherwise a frame and the page text.
[[nodiscard]] bool settings_modal_present(bool projected) noexcept;
// The end of a page projection: the focus ring follows the keyboard and the scene updates.
[[nodiscard]] bool settings_modal_update(SettingsModal& modal) noexcept;
// Rebuilds the page text unless the scene's own text is current.
[[nodiscard]] bool settings_modal_sync_text(const SettingsModal& modal) noexcept;
// Updates the scene and rebuilds the page text only when the scene changed it.
[[nodiscard]] bool settings_modal_refresh(SettingsModal& modal) noexcept;
// The touch shell's settings surfaces as pages: a modal (a dialog, a channel's or a server's settings) opening away
// from the stack pushes the settings page before its first layout (the push is its one entrance), and lays out in the
// pages' pane space while the stack shows them, else in the window: with `list` as Settings' list and section, else as
// one page (settings_modal_pages_viewport). settings_modal_viewport lays a modal of more than one page out with its
// list, a dialog as one page. Elsewhere a modal lays out in the window and opening pushes nothing.
void settings_modal_open_page() noexcept;
UiRect settings_modal_pages_viewport(SettingsModal& modal, bool list) noexcept;
UiRect settings_modal_viewport(SettingsModal& modal) noexcept;

}
