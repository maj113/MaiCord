#include "custom_status.hpp"
#include "account_presentation.hpp"
#include "self_status.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "profile.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/ui/text/timestamp_format.hpp"
#endif
#include "../guild/channel_overview.hpp"
#include "../settings/layer.hpp"
#include "../settings/modal.hpp"
#include "../settings/user_settings.hpp"
#include "../shell/state.hpp"
#include "account_access.hpp"
#include "maicord/model/chat/bounded_edit.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/utf.hpp"

#include "maicord/os/local_time.hpp"
#include "maicord/app/gateway/client.hpp"

namespace maicord::app_detail {
namespace {
struct Request {
    SelfCustomStatus projected;
    u64 account_scope, expired_created_at, expires_at_ms;
    bool projected_known;
} request;

// The custom status the settings store holds: the user's edit, else the server's.
bool saved(SelfCustomStatus* output) noexcept {
    ConstSlice<u8> group{};
    reset_value(output);
    return application_user_settings_group(user_settings_status, &group) &&
           self_status_settings_read_custom(group, output);
}
void scope() noexcept {
    if (request.account_scope == g_app.plugin_account_scope_serial) return;
    reset_value(&request);
    request.account_scope = g_app.plugin_account_scope_serial;
}
u64 local_ms_of_day() noexcept {
    CalendarTime now{};
    local_time_now(&now);
    return ((static_cast<u64>(now.wHour) * 60 + now.wMinute) * 60 + now.wSecond) * 1000 + now.wMilliseconds;
}
// The account's own rows (member list, profile card, account panel) read the
// global appearance; server presence for the same user replaces it.
// `effective` is the status to show when `known`: the queued choice, else the saved one.
void project_appearance(u64 unix_now, bool known, SelfCustomStatus& effective) noexcept {
    // The scheduler reads this expiry, so that it does not decode the settings in each loop turn.
    request.expires_at_ms = known && effective.present ? effective.expires_at_ms : 0;
    if (!known || !g_app.account_ui) return;
    if (!self_custom_status_active(effective, unix_now)) reset_value(&effective);
    if (request.projected_known && self_custom_status_equal(request.projected, effective)) return;
    auto& users = g_app.account_ui->user_store;
    const u64 self = g_app.account_ui->chat_state.self_user_id;
    if (!self) return;
    UserAppearance appearance{};
    appearance.user_id = self;
    appearance.fields = appearance_activity | appearance_custom_status;
    const u32 text = utf8_copy_truncated(appearance.activity.data, sizeof(appearance.activity.data),
                                         {effective.text, effective.text_bytes});
    appearance.activity.bytes = static_cast<u16>(text);
    const u32 emoji = minimum<u32>(effective.emoji_name_bytes, sizeof(appearance.status_emoji.data));
    copy_bytes(appearance.status_emoji.data, effective.emoji_name, emoji);
    appearance.status_emoji.bytes = static_cast<u16>(emoji);
    appearance.status_emoji_id = effective.emoji_id;
    if (!user_appearance_upsert(&users.appearance, appearance)) return;
    saturating_increment(users.revision);
    copy_value(&request.projected, effective);
    request.projected_known = true;
    if (g_app.renderer_ready) refresh_account_text(true);
    application_request_frame();
}
void project_appearance(u64 unix_now) noexcept {
    SelfCustomStatus effective;
    const bool known = application_custom_status_snapshot(&effective);
    project_appearance(unix_now, known, effective);
}

constexpr u64 kPageOwner = 0x4d41494353544154ull;
constexpr UiPageKey kPage{kPageOwner, 1};
constexpr u32 kMenuChoiceBase = 1'000;
enum : u64 { control_emoji = 1, control_text, control_clear, control_remove, control_gap };
// The official order; each label maps to a clear-after choice.
constexpr char kClearLabels[] = "Today\0" "4 hours\0" "1 hour\0" "30 minutes\0" "Don't clear\0";
constexpr SelfCustomStatusClear kClearChoices[]{SelfCustomStatusClear::today, SelfCustomStatusClear::hours_4,
                                                SelfCustomStatusClear::hour_1, SelfCustomStatusClear::minutes_30,
                                                SelfCustomStatusClear::never};
constexpr u32 kClearCount = sizeof(kClearChoices) / sizeof(kClearChoices[0]);
static_assert(name_list_count(kClearLabels) == kClearCount);
Utf8View clear_views[kClearCount];
constexpr u32 kEmojiInputBytes = 96;

struct Form : SettingsDialog {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page adds a Clear Status card (after the gap that parts it from the rows above).
    UiSettingsControl controls[5];
#else
    UiSettingsControl controls[3];
#endif
    UiSettingsEditor editors[2];
    UiSettingsFooter footer;
    MessageComposer models[2];
    BoundedEdit bindings[2];
    PopupItem popup_items[kClearCount];
    char emoji[kEmojiInputBytes];
    char text[kSelfCustomStatusTextBytes];
    u64 lifetime, account_scope;
    u32 clear_index;
    Utf8View status;
    bool invalid, had_status;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's preview card above the fields (the official mobile client's "Set your status"): the account's
    // card as the profile editor previews it, its bubble showing the typed status. The page has no footer buttons:
    // its Save sits in the header, Clear Status is a row of its own, and the "Clear at" row shows when the status
    // clears.
    ProfileScene preview;
    UserProfile preview_profile;
    UiSettingsControlPresentation presentation[5];
    char clears_at[64];
    // An edit or a choice since the page opened: Save takes it.
    bool changed;
    // The scene's revision when the preview last stood where the aside is: a scene that lays out again moves it.
    decltype(UiSettingsScene::revision) preview_seen;
#endif
};
Form* form;
u64 lifetime_serial;

using Editors = SettingsEditors<&form, application_custom_status_active>;

void load_editor(u32 index, u32 bytes) noexcept {
    Editors::load(index, bytes, index ? kSelfCustomStatusTextCodepoints : 16, false);
}
u32 editor_of(u64 control) noexcept {
    return control == control_emoji ? 0 : control == control_text ? 1 : 2;
}
#if defined(MAICORD_TOUCH_SHELL)
// Lays the preview card out where the scene puts its aside (above the fields on a phone), first at its own size so
// the scene can reserve its height; publishes it to the renderer while it shows. True: a card that cannot be laid out
// only leaves the page without its preview. On a phone's page the card takes the column's width, as Discord's: its
// width asks for the whole page, which the scene narrows to the column.
bool lay_preview() noexcept {
    auto& f = *form;
    auto& s = f.preview;
    UiRect heading{}, card{}, clip{};
    const bool placed = ui_settings_scene_aside(f.scene, &heading, &card, &clip);
    const float page = f.scene.stack_width;
    const UiRect anchor = placed ? card : UiRect{0, 0, page > 0 ? page - 2 * kUiTouchCardMargin : 300.f, 400};
    const UiRect viewport = placed ? clip : application_viewport_dips();
    s.status_draft = {f.text, static_cast<u32>(message_composer_text(f.models[1]).bytes)};
    bool laid = false;
    if (s.active) {
        s.anchor = anchor;
        laid = profile_scene_layout(&s, viewport, true);
    } else {
        const u64 self = g_app.account_ui->chat_state.self_user_id;
        application_profile_seed(&f.preview_profile, self, 0);
        s.presentation = ProfilePresentation::preview;
        s.phase = ProfilePhase::ready;
        s.presence = application_self_presence(self);
        s.reduced_motion = application_reduced_motion();
        s.media_dpi = static_cast<u16>(g_app.renderer.dpi);
        s.measure = &g_app.account_ui->text_measure_cache;
        laid = profile_scene_open(&s, &f.preview_profile, &g_app.account_ui->chat_state, &g_app.account_ui->user_store,
                                  self, anchor, viewport);
    }
    f.content.aside_row = 0;
    f.content.aside_width = laid ? (page > 0 ? page : ui_rect_width(s.rectangle)) : 0;
    f.content.aside_height = laid ? s.preview_height : 0;
    g_app.renderer.settings_profile_preview = laid && placed ? &s : nullptr;
    return true;
}
// Whether the preview is no longer where the scene's aside is: the page lays out again in the stack's rest pane space
// when it settles, a page away from the one it slid in on.
bool preview_moved() noexcept {
    auto& f = *form;
    if (!f.preview.active || f.scene.revision == f.preview_seen) return false;
    f.preview_seen = f.scene.revision;
    return !ui_settings_scene_aside_holds(f.scene, f.preview.anchor, f.preview.viewport,
                                          g_app.renderer.settings_profile_preview == &f.preview);
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// The touch page (the official mobile client's "Set your status"): "Clear at" shows when a status saved now clears
// ("Tomorrow at 8:31 PM"), a saved status gets a red Clear Status card, Save (in the header) waits for a change, and
// the footer has no Clear button.
void project_touch() noexcept {
    auto& f = *form;
    const u64 now = clock_unix_milliseconds();
    SelfCustomStatus probe{};
    const auto when = self_custom_status_build({}, utf8_literal("x"), kClearChoices[f.clear_index], now,
                                               local_ms_of_day(), &probe) && probe.expires_at_ms
                          ? format_timestamp_calendar(probe.expires_at_ms / 1000, now / 1000,
                                                      {f.clears_at, sizeof(f.clears_at)})
                          : TimestampFormatResult{};
    f.controls[2].label = utf8_literal("Clear at");
    f.controls[2].detail = when.ok ? Utf8View{f.clears_at, when.bytes} : clear_views[kClearCount - 1];
    // A group without a title is the gap between two cards; the danger card's row has the critical glyph and label.
    f.controls[3] = {control_gap, {}, {}, UiSettingsControlKind::category, true, false, {}, 0, {}, nullptr};
    f.controls[4] = {control_remove, utf8_literal("Clear Status"), {}, UiSettingsControlKind::action, true, false,
                     {}, 0, {}, nullptr};
    f.presentation[4] = {UiSettingsVariant::critical, 0, kUiSettingsNoDefault, 0,
                         static_cast<u8>(static_cast<u32>(UiIcon::close) + 1), 0};
    f.content.controls.count = f.had_status ? 5 : 3;
    f.content.presentation = f.presentation;
    f.footer.reset_label = {};
    f.footer.can_save = f.footer.can_save && f.changed;
}
#endif
bool project() noexcept {
    if (!application_custom_status_active()) return true;
    auto& f = *form;
    f.controls[0] = {control_emoji, utf8_literal("Emoji"), {}, UiSettingsControlKind::edit, true, false, {}, 0, {},
                     Editors::view(0, control_emoji, utf8_literal("😀 or <:name:id>"), true)};
    f.controls[1] = {control_text, utf8_literal("Status"), {}, UiSettingsControlKind::edit, true, false, {}, 0, {},
                     Editors::view(1, control_text, utf8_literal("Type a status"), true)};
    name_list_views(clear_views, kClearLabels, kClearCount);
    f.controls[2] = {control_clear, utf8_literal("Clear after"), {}, UiSettingsControlKind::choice, true, false,
                     {clear_views, kClearCount}, f.clear_index, {}, nullptr};
    const bool connected = application_custom_status_available();
    f.footer = {f.invalid             ? utf8_literal("Use one emoji and up to 128 characters.")
                : !connected          ? utf8_literal("Your status can be set when MaiCord is connected.")
                : f.status.bytes      ? f.status
                                      : utf8_literal("Everyone who can see you sees your status."),
                utf8_literal("Save"),
                utf8_literal("Clear status"),
                true,
                connected,
                false,
                f.invalid};
    f.content.controls = {f.controls, 3};
    f.content.footer = &f.footer;
#if defined(MAICORD_TOUCH_SHELL)
    project_touch();
    lay_preview();
#endif
    ++f.content.revision;
#if defined(MAICORD_TOUCH_SHELL)
    return settings_modal_update(f) && lay_preview();
#else
    return settings_modal_update(f);
#endif
}
bool repaint() noexcept { return settings_modal_present(project()); }
void save() noexcept {
    auto& f = *form;
    SelfCustomStatus built{};
    if (!self_custom_status_build({f.emoji, static_cast<u32>(message_composer_text(f.models[0]).bytes)},
                                  {f.text, static_cast<u32>(message_composer_text(f.models[1]).bytes)},
                                  kClearChoices[f.clear_index], clock_unix_milliseconds(), local_ms_of_day(),
                                  &built)) {
        f.invalid = true;
        repaint();
        return;
    }
    if (!application_custom_status_request(&built)) {
        f.status = utf8_literal("Your status couldn't be saved. Try again.");
        repaint();
        return;
    }
    application_custom_status_close();
}
// The hooks run only through the form's own layer, so the form exists whenever they run.
void activate(SettingsLayer*, const SettingsLayerActivation& activation) noexcept {
    auto& f = *form;
    const auto target = activation.value.target;
    switch (target.kind) {
    case UiSettingsTargetKind::close:
        application_custom_status_close();
        return;
    case UiSettingsTargetKind::save:
        save();
        return;
    case UiSettingsTargetKind::reset:
#if defined(MAICORD_TOUCH_SHELL)
    clear:
#endif
        // A saved status is cleared; an unsaved one only empties the form.
        if (!f.had_status) {
            load_editor(0, 0);
            load_editor(1, 0);
            f.invalid = false;
            repaint();
        } else if (application_custom_status_request(nullptr)) application_custom_status_close();
        return;
    case UiSettingsTargetKind::control: break;
    default: return;
    }
    if (editor_of(target.control_id) < 2) {
        settings_layer_focus(&f.layer, target);
        return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's Clear Status row is the footer's Clear button.
    if (target.control_id == control_remove) goto clear;
#endif
    if (target.control_id != control_clear) return;
    for (u32 i = 0; i < kClearCount; ++i) {
        reset_value(&f.popup_items[i]);
        f.popup_items[i].label = clear_views[i];
        f.popup_items[i].action = kMenuChoiceBase + i;
        f.popup_items[i].flags = static_cast<u16>(popup_item_enabled | (i == f.clear_index ? popup_item_checked : 0));
    }
    settings_layer_open_choice(&f.layer, kPageOwner, {f.popup_items, kClearCount}, activation.anchor, 200);
}
void choose(SettingsLayer*, u32 action) noexcept {
    if (action < kMenuChoiceBase || action - kMenuChoiceBase >= kClearCount) return;
    form->clear_index = action - kMenuChoiceBase;
#if defined(MAICORD_TOUCH_SHELL)
    form->changed = true;
#endif
    repaint();
}
bool edited(SettingsLayer*, u64 control) noexcept {
    if (editor_of(control) > 1) return false;
    form->invalid = false;
#if defined(MAICORD_TOUCH_SHELL)
    form->changed = true;
#endif
    return true;
}
SettingsLayerEditor editor_hook(SettingsLayer*, u64 control) noexcept {
    const u32 index = editor_of(control);
    return index > 1 ? SettingsLayerEditor{} : SettingsLayerEditor{&form->models[index], &form->bindings[index], false};
}
constexpr SettingsLayerHooks kHooks{editor_hook,
                                    edited,
                                    activate,
                                    choose,
                                    settings_hook_close<application_custom_status_close>,
                                    settings_hook<repaint>,
                                    nullptr,
                                    settings_hook<application_custom_status_active>};
}

bool application_custom_status_snapshot(SelfCustomStatus* output) noexcept {
    scope();
    return saved(output);
}

bool application_custom_status_available() noexcept {
    SelfCustomStatus ignored;
    return g_app.account.instance && account_module_self_status_snapshot(g_app.account.instance).available &&
           saved(&ignored);
}

bool application_custom_status_request(const SelfCustomStatus* status) noexcept {
    scope();
    ConstSlice<u8> group{};
    u8 output[kSelfStatusSettingsMaximumGroupBytes + 704];
    if (!application_user_settings_group(user_settings_status, &group)) return false;
    const auto written = self_status_settings_write_custom(group, status, {output, sizeof(output)});
    if (!written.ok() || !application_self_status_publish({output, written.bytes})) return false;
    project_appearance(clock_unix_milliseconds());
    return true;
}

void application_custom_status_tick() noexcept {
    scope();
    const u64 unix_now = clock_unix_milliseconds();
    SelfCustomStatus current;
    const bool known = saved(&current);
    // The client clears an expired status itself; do it once per status.
    if (known && current.present && current.expires_at_ms && current.expires_at_ms <= unix_now &&
        request.expired_created_at != current.created_at_ms + 1) {
        request.expired_created_at = current.created_at_ms + 1;
        application_custom_status_request(nullptr);
        return;
    }
    project_appearance(unix_now, known, current);
}

u64 application_custom_status_next_wake() noexcept {
    // A past expiry is handled once by the tick; only a future one schedules.
    const u64 expiry = request.expires_at_ms, unix_now = expiry ? clock_unix_milliseconds() : 0;
    return expiry > unix_now ? clock_monotonic_milliseconds() + (expiry - unix_now) : 0;
}

void application_custom_status_clear() noexcept { reset_value(&request); }

bool application_custom_status_open() noexcept {
    if (!g_app.account_ui || g_app.login.visible || !g_app.renderer_ready || g_app.text_form ||
        application_channel_overview_active() || !application_custom_status_available())
        return false;
    settings_modal_yield();
    if (!form) {
        form = settings_modal_allocate<Form>(kHooks);
        if (!form) return false;
        message_composer_initialize(&form->models[0], {form->emoji, sizeof(form->emoji)});
        message_composer_initialize(&form->models[1], {form->text, sizeof(form->text)});
    }
    auto& f = *form;
    f.lifetime = ++lifetime_serial;
    f.account_scope = g_app.plugin_account_scope_serial;
    f.invalid = false;
#if defined(MAICORD_TOUCH_SHELL)
    f.changed = false;
#endif
    reset_value(&f.status);
    SelfCustomStatus current;
    const bool known = application_custom_status_snapshot(&current) &&
                       self_custom_status_active(current, clock_unix_milliseconds());
    f.had_status = known;
    u32 emoji = 0;
    if (known && current.emoji_id) {
        // "<:" name ":" id ">": a name of at most kSelfCustomStatusEmojiBytes and 20 digits always fit.
        static_assert(kSelfCustomStatusEmojiBytes + 20 + 4 <= kEmojiInputBytes);
        char digits[20];
        const u32 count = decimal_write(digits, current.emoji_id);
        f.emoji[emoji++] = '<';
        f.emoji[emoji++] = ':';
        copy_bytes(f.emoji + emoji, current.emoji_name, current.emoji_name_bytes);
        emoji += current.emoji_name_bytes;
        f.emoji[emoji++] = ':';
        copy_bytes(f.emoji + emoji, digits, count);
        emoji += count;
        f.emoji[emoji++] = '>';
    } else if (known) {
        copy_bytes(f.emoji, current.emoji_name, current.emoji_name_bytes);
        emoji = current.emoji_name_bytes;
    }
    const u32 text = known ? current.text_bytes : 0;
    if (text) copy_bytes(f.text, current.text, text);
    f.clear_index = known && !current.expires_at_ms ? kClearCount - 1 : 0;
#if defined(MAICORD_TOUCH_SHELL)
    if (!settings_dialog_begin(f, kPage, utf8_literal("Set your status")))
#else
    if (!settings_dialog_begin(f, kPage, utf8_literal("Set a custom status")))
#endif
        return false;
    load_editor(0, emoji);
    load_editor(1, text);
    if (settings_dialog_show(f, kPage, control_text, true, project) && repaint()) return true;
    application_custom_status_close(false);
    return false;
}

bool application_custom_status_active() noexcept { return form && form->scene.active; }
#if defined(MAICORD_TOUCH_SHELL)
ProfileScene* application_custom_status_preview() noexcept {
    return application_custom_status_active() && form->preview.active ? &form->preview : nullptr;
}
#endif

void application_custom_status_close(bool restore_focus) noexcept {
    if (!application_custom_status_active()) return;
    settings_modal_suspend(*form);
#if defined(MAICORD_TOUCH_SHELL)
    if (g_app.renderer.settings_profile_preview == &form->preview)
        g_app.renderer.settings_profile_preview = nullptr;
    profile_scene_release(&form->preview);
#endif
    settings_modal_close(*form, restore_focus && g_app.account_ui && !g_app.login.visible);
}

void application_custom_status_release() noexcept {
    application_custom_status_close(false);
    if (!form) return;
    for (auto& model : form->models) message_composer_release(&model);
    settings_modal_free(form);
}

bool application_custom_status_synchronize() noexcept {
    if (!application_custom_status_active()) return true;
    auto& f = *form;
    if (!g_app.account_ui || g_app.login.visible || f.account_scope != g_app.plugin_account_scope_serial) {
        application_custom_status_close(false);
        return true;
    }
    if (settings_layer_choice_lapsed(f.layer)) return repaint();
#if defined(MAICORD_TOUCH_SHELL)
    // The preview card follows its page to wherever the stack lays it out, in the frame that shows it there.
    return settings_modal_refresh(f) && (!preview_moved() || (lay_preview() && settings_modal_present(true)));
#else
    return settings_modal_refresh(f);
#endif
}

SettingsLayer* application_custom_status_settings_layer() noexcept { return form ? &form->layer : nullptr; }
}
