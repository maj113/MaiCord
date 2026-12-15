#include "maicord/ui/chat/unread_banner_scene.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"

namespace maicord {
namespace {
constexpr Utf8View kMarkRead = utf8_literal("Mark as read");
constexpr Utf8View kJumpPresent = utf8_literal("Jump to present");
constexpr Utf8View kOlderMessages = utf8_literal("You're viewing older messages");
constexpr UiMotionStyle kMotion{kUiUnreadBannerMotionMs, UiMotionCurve::ease_out};

// Notice card text: a bold title line over the wrapped description (up to
// four lines). Narrow cards move the actions to their own row below.
constexpr float kNoticeTitleLine = 22, kNoticeTextLine = 18, kNoticePadding = 10, kNoticeTextLeft = 46,
                kNoticeActionHeight = 32, kNoticeStackWidth = 520, kNoticeTextEm = 13.5f;
float notice_width(const UiUnreadBannerScene& s) noexcept {
    const float inset = minimum(s.style.banner_inset, ui_rect_width(s.viewport) * .1f);
    return maximum(0.f, ui_rect_width(s.viewport) - inset * 2);
}
bool notice_actions(const UiUnreadBannerScene& s) noexcept {
    return s.notice_primary_bytes || s.notice_secondary_bytes;
}
bool notice_stacked(const UiUnreadBannerScene& s) noexcept {
    return notice_actions(s) && notice_width(s) < kNoticeStackWidth;
}
float notice_button(const UiUnreadBannerScene& s) noexcept {
    return minimum(s.style.notice_button, notice_width(s) * .22f);
}
// Right edge of the text column, relative to the card's left edge.
float notice_text_right(const UiUnreadBannerScene& s) noexcept {
    const float width = notice_width(s), button = notice_button(s);
    if (notice_stacked(s) || !notice_actions(s)) return width - 12;
    const u32 buttons = (s.notice_primary_bytes ? 1u : 0u) + (s.notice_secondary_bytes ? 1u : 0u);
    return width - 12 - button * static_cast<float>(buttons) - 8 * static_cast<float>(buttons - 1) - 12;
}
u32 notice_lines(const UiUnreadBannerScene& s) noexcept {
    if (!s.notice_text_bytes) return 0;
    const u32 lines = ui_settings_text_lines({s.notice_text, s.notice_text_bytes}, kNoticeTextEm,
                                             maximum(1.f, notice_text_right(s) - kNoticeTextLeft));
    return clamp_value(lines, 1u, 4u);
}
float notice_height(const UiUnreadBannerScene& s) noexcept {
    const float text = kNoticePadding * 2 + kNoticeTitleLine + kNoticeTextLine * static_cast<float>(notice_lines(s));
    return maximum(s.style.notice_height, text + (notice_stacked(s) ? kNoticeActionHeight + kNoticePadding : 0));
}
// Geometry slides by the remaining distance; interaction waits for settle.
float notice_extent(const UiUnreadBannerScene& s) noexcept {
    return s.notice_id || s.notice_motion.value > 0 ? (notice_height(s) + s.style.notice_gap * 2) * s.notice_motion.value
                                                    : 0;
}
UiRect notice_rectangle(const UiUnreadBannerScene& s) noexcept {
    const auto& st = s.style;
    const float level = s.notice_motion.value, height = notice_height(s);
    const float inset = minimum(st.banner_inset, ui_rect_width(s.viewport) * .1f);
    const float top = s.viewport.top + st.notice_gap - (height + st.notice_gap) * (1.f - level);
    return {s.viewport.left + inset, top, s.viewport.right - inset, top + height};
}
u8 copy_text(char* output, u32 capacity, const Utf8View& text) noexcept {
    if (!text.data || !utf8_validate(text).valid) return 0;
    return static_cast<u8>(utf8_copy_truncated(output, capacity, text));
}
UiRect banner_rectangle(const UiUnreadBannerScene& s) noexcept {
    const auto& st = s.style;
    const float level = s.banner_motion.value;
    const float top = s.viewport.top + notice_extent(s) - st.banner_height * (1.f - level);
    const float inset = minimum(st.banner_inset, ui_rect_width(s.viewport) * .1f);
    return {s.viewport.left + inset, top, s.viewport.right - inset, top + st.banner_height};
}
UiRect pill_rectangle(const UiUnreadBannerScene& s) noexcept {
    const auto& st = s.style;
    const float level = s.pill_motion.value;
    const float width = minimum(st.pill_width, ui_rect_width(s.viewport) - 32);
    const float center = (s.viewport.left + s.viewport.right) * .5f;
    const float bottom = s.viewport.bottom - st.pill_bottom * level + st.pill_height * (1.f - level);
#if defined(MAICORD_TOUCH_SHELL)
    // Touch: a pill-high square 16 in from the timeline's right edge.
    if (s.touch)
        return {s.viewport.right - 16 - st.pill_height, bottom - st.pill_height, s.viewport.right - 16, bottom};
#endif
    return {center - width * .5f, bottom - st.pill_height, center + width * .5f, bottom};
}
// A floating card of the banner elevation (a notice or the jump pill): soft shadow, then the surface, faded by `level`.
bool banner_card(PaintStream* out, const UiRect& r, const Theme& theme, float radius, float level) noexcept {
    const auto surface = ui_surface_style(theme, UiElevation::banner);
    const Color fill = ui_theme_color_alpha(surface.fill, level), border = ui_theme_color_alpha(surface.border, level);
    return paint_stream_push_rounded(out, {r.left, r.top + 2, r.right, r.bottom + 2},
                                     ui_theme_color_alpha(theme.tokens.overlay.shadow_soft, level), radius) &&
           ui_surface_paint(out, r, theme, UiElevation::banner, radius, &fill, &border);
}
} // namespace

u32 ui_unread_banner_format_label(u32 count, bool estimated, Utf8View since, Slice<char> output) noexcept {
    if (!count) return 0;
    char text[kUiUnreadBannerLabelBytes];
    TextWriter writer{{text, sizeof(text)}};
    writer.number(count);
    if (estimated) writer.add("+");
    writer.add(count == 1 && !estimated ? utf8_literal(" new message") : utf8_literal(" new messages"));
    if (since.bytes) {
        writer.add(" since ");
        writer.add(since);
    }
    const u32 used = writer.finish();
    if (!used || used > output.count) return 0;
    copy_bytes(output.data, text, used);
    return used;
}

Utf8View ui_unread_banner_since_text(UiUnreadBannerSince* cache, u64 since_seconds, u64 now_seconds, u32 revision,
                                     const UiUnreadBannerSinceSource& source) noexcept {
    if (!since_seconds) return {};
    const u64 minute = now_seconds / 60;
    const u64 day = cache->valid && cache->minute == minute ? cache->day : source.day(source.context, now_seconds);
    cache->minute = minute;
    if (cache->valid && cache->since_seconds == since_seconds && cache->revision == revision && cache->day == day)
        return {cache->text, cache->bytes};
    cache->since_seconds = since_seconds;
    cache->revision = revision;
    cache->day = day;
    cache->bytes = static_cast<u8>(source.format(source.context, since_seconds, now_seconds,
                                                 {cache->text, sizeof(cache->text)}));
    cache->valid = true;
    return {cache->text, cache->bytes};
}

bool ui_unread_banner_set_notice(UiUnreadBannerScene* scene, const UiBannerNotice* notice) noexcept {
    const UiBannerNotice none{};
    const auto& n = notice && notice->id && notice->title.bytes ? *notice : none;
    char title[kUiBannerNoticeTitleBytes], text[kUiBannerNoticeTextBytes];
    char primary[kUiBannerNoticeActionBytes], secondary[kUiBannerNoticeActionBytes];
    const u8 title_bytes = copy_text(title, sizeof(title), n.title);
    const u8 text_bytes = copy_text(text, sizeof(text), n.description);
    const u8 primary_bytes = copy_text(primary, sizeof(primary), n.primary);
    const u8 secondary_bytes = copy_text(secondary, sizeof(secondary), n.secondary);
    // An outgoing card keeps its text while it slides away.
    if (!n.id && scene->notice_motion.value > 0) {
        const bool changed = scene->notice_id != 0;
        scene->notice_id = 0;
        if (changed) ++scene->revision;
        return changed;
    }
    const bool changed = scene->notice_id != n.id || scene->notice_warning != n.warning || scene->notice_busy != n.busy ||
                         scene->notice_glyph != n.icon ||
                         scene->notice_title_bytes != title_bytes || scene->notice_text_bytes != text_bytes ||
                         scene->notice_primary_bytes != primary_bytes || scene->notice_secondary_bytes != secondary_bytes ||
                         !bytes_equal(scene->notice_title, title, title_bytes) ||
                         !bytes_equal(scene->notice_text, text, text_bytes) ||
                         !bytes_equal(scene->notice_primary, primary, primary_bytes) ||
                         !bytes_equal(scene->notice_secondary, secondary, secondary_bytes);
    if (!changed) return false;
    scene->notice_id = n.id;
    scene->notice_warning = n.warning;
    scene->notice_busy = n.busy;
    scene->notice_glyph = n.icon;
    copy_bytes(scene->notice_title, title, title_bytes);
    copy_bytes(scene->notice_text, text, text_bytes);
    copy_bytes(scene->notice_primary, primary, primary_bytes);
    copy_bytes(scene->notice_secondary, secondary, secondary_bytes);
    scene->notice_title_bytes = title_bytes;
    scene->notice_text_bytes = text_bytes;
    scene->notice_primary_bytes = primary_bytes;
    scene->notice_secondary_bytes = secondary_bytes;
    ++scene->revision;
    return true;
}

bool ui_unread_banner_update(UiUnreadBannerScene* scene, const UiUnreadBannerView& view, Utf8View label,
                             UiRect viewport, UiWidgetReference text_owner, u64 now_ms, bool animate) noexcept {
    const bool usable = ui_rect_valid(viewport) && ui_rect_width(viewport) >= 160 &&
                        ui_rect_height(viewport) >= 96 && ui_widget_reference_resolve(text_owner) && view.channel_id;
    UiUnreadBannerView next = usable ? view : UiUnreadBannerView{};
    if (!label.bytes || label.bytes > kUiUnreadBannerLabelBytes || !utf8_validate(label).valid)
        next.banner = false;
    // A channel switch starts from hidden instead of sliding stale content.
    const UiMotionScope scope{next.channel_id ? next.channel_id : 1, 1};
    if (scene->view.channel_id != next.channel_id) {
        ui_motion_transition_reset(&scene->banner_motion, scope, 0);
        ui_motion_transition_reset(&scene->pill_motion, scope, 0);
        ui_motion_transition_reset(&scene->notice_motion, scope, 0);
    }
    const bool notice = usable && scene->notice_id != 0;
    bool changed_notice = ui_motion_transition_tick(&scene->notice_motion, scope, notice ? 1.f : 0.f, now_ms, kMotion,
                                                    !animate);
    bool changed = ui_motion_transition_tick(&scene->banner_motion, scope, next.banner ? 1.f : 0.f, now_ms, kMotion,
                                             !animate) || changed_notice;
    changed = ui_motion_transition_tick(&scene->pill_motion, scope, next.jump ? 1.f : 0.f, now_ms, kMotion,
                                        !animate) || changed;
    const bool keep_label = !next.banner && scene->banner_motion.value > 0;
    if (!keep_label) {
        const u16 bytes = next.banner ? static_cast<u16>(label.bytes) : 0;
        if (bytes != scene->label_bytes || !bytes_equal(scene->label, label.data, bytes)) {
            copy_bytes(scene->label, label.data, bytes);
            scene->label_bytes = bytes;
            changed = true;
        }
    }
    // Compare the stored (possibly cleared) forms: comparing raw inputs against
    // the padded view would report a change on every frame while the banner is
    // unusable (login, settings), requesting another present each time.
    const UiRect stored_viewport = usable ? viewport : UiRect{};
    const UiWidgetReference stored_owner = usable ? text_owner : UiWidgetReference{};
    changed = changed || !ui_rect_equal(scene->viewport, stored_viewport) ||
              scene->text_owner.manager != stored_owner.manager ||
              !ui_widget_handle_equal(scene->text_owner.handle, stored_owner.handle) ||
              scene->view.channel_id != next.channel_id || scene->view.since_unix_ms != next.since_unix_ms ||
              scene->view.count != next.count || scene->view.count_estimated != next.count_estimated ||
              scene->view.banner != next.banner || scene->view.jump != next.jump;
    const u64 since = keep_label ? scene->view.since_unix_ms : next.since_unix_ms;
    scene->view = next;
    scene->view.since_unix_ms = since;
    scene->viewport = stored_viewport;
    scene->text_owner = stored_owner;
    if (!usable) {
        scene->banner = scene->banner_label = scene->banner_action = scene->pill = {};
        scene->notice = scene->notice_icon = scene->notice_title_rect = scene->notice_text_rect = {};
        scene->notice_primary_rect = scene->notice_secondary_rect = {};
    } else {
        scene->notice = notice_rectangle(*scene);
        const auto r = scene->notice;
        const bool stacked = notice_stacked(*scene);
        const float half = kNoticeActionHeight * .5f;
        const float middle = stacked ? r.bottom - kNoticePadding - half : (r.top + r.bottom) * .5f;
        float button = notice_button(*scene);
        if (stacked) {
            const float row = r.right - 12 - (r.left + kNoticeTextLeft);
            button = scene->notice_primary_bytes && scene->notice_secondary_bytes ? (row - 8) * .5f : row;
        }
        scene->notice_secondary_rect = scene->notice_secondary_bytes
                                           ? UiRect{r.right - 12 - button, middle - half, r.right - 12, middle + half}
                                           : UiRect{};
        const float primary_right = scene->notice_secondary_bytes ? scene->notice_secondary_rect.left - 8 : r.right - 12;
        scene->notice_primary_rect = scene->notice_primary_bytes
                                         ? UiRect{primary_right - button, middle - half, primary_right, middle + half}
                                         : UiRect{};
        const float text_right = r.left + notice_text_right(*scene);
        const float title_top = r.top + kNoticePadding, text_top = title_top + kNoticeTitleLine;
        const float icon_middle = stacked ? title_top + kNoticeTitleLine * .5f : (r.top + r.bottom) * .5f;
        scene->notice_icon = {r.left + 14, icon_middle - 10, r.left + 34, icon_middle + 10};
        scene->notice_title_rect = {r.left + kNoticeTextLeft, title_top, text_right, text_top};
        scene->notice_text_rect = {r.left + kNoticeTextLeft, text_top, text_right,
                                   text_top + kNoticeTextLine * static_cast<float>(maximum(1u, notice_lines(*scene)))};
        const auto& st = scene->style;
        scene->banner = banner_rectangle(*scene);
        const float action = minimum(st.action_width, ui_rect_width(scene->banner) * .4f);
        scene->banner_action = {scene->banner.right - action, scene->banner.top, scene->banner.right,
                                scene->banner.bottom};
        scene->banner_label = {scene->banner.left + 12, scene->banner.top, scene->banner_action.left - 8,
                               scene->banner.bottom};
        scene->pill = pill_rectangle(*scene);
    }
    if (!ui_unread_banner_visible(*scene)) scene->hovered = UiUnreadBannerAction::none;
    if (changed) ++scene->revision;
    return changed;
}

u64 ui_unread_banner_next_wake(const UiUnreadBannerScene& scene, bool animate) noexcept {
    const u64 a = ui_motion_transition_next_wake(scene.banner_motion, scene.banner_motion.scope, !animate);
    const u64 b = ui_motion_transition_next_wake(scene.pill_motion, scene.pill_motion.scope, !animate);
    const u64 c = ui_motion_transition_next_wake(scene.notice_motion, scene.notice_motion.scope, !animate);
    return earliest_deadline(earliest_deadline(a, b), c);
}

bool ui_unread_banner_visible(const UiUnreadBannerScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    const bool older = scene.older_loading;
#else
    constexpr bool older = false;
#endif
    return ui_widget_reference_resolve(scene.text_owner) && ui_rect_has_area(scene.viewport) &&
           (older || scene.banner_motion.value > 0 || scene.pill_motion.value > 0 || scene.notice_motion.value > 0);
}

void ui_unread_banner_occluders(const UiUnreadBannerScene& scene, UiRect (&occluders)[2]) noexcept {
    occluders[0] = occluders[1] = UiRect{};
    if (!ui_unread_banner_visible(scene)) return;
    if (scene.banner_motion.value > 0 && scene.label_bytes)
        occluders[0] = ui_rect_intersection(scene.banner, scene.viewport);
    if (scene.notice_motion.value > 0 && scene.notice_title_bytes) {
        // The card and the bar below it stack; one occluder spans both.
        const auto card = ui_rect_intersection(scene.notice, scene.viewport);
        occluders[0] = ui_rect_has_area(occluders[0]) ? UiRect{minimum(card.left, occluders[0].left), card.top,
                                                               maximum(card.right, occluders[0].right),
                                                               maximum(card.bottom, occluders[0].bottom)}
                                                      : card;
    }
    if (scene.pill_motion.value > 0) occluders[1] = ui_rect_intersection(scene.pill, scene.viewport);
    for (auto& occluder : occluders)
        if (!ui_rect_has_area(occluder)) reset_value<UiRect>(&occluder);
}

UiUnreadBannerAction ui_unread_banner_hit_test(const UiUnreadBannerScene& scene, float x, float y) noexcept {
    if (!ui_unread_banner_visible(scene) || !ui_rect_contains(scene.viewport, x, y))
        return UiUnreadBannerAction::none;
    if (scene.notice_id && scene.notice_motion.value >= 1 && ui_rect_contains(scene.notice, x, y)) {
        if (scene.notice_busy) return UiUnreadBannerAction::none;
        if (scene.notice_primary_bytes && ui_rect_contains(scene.notice_primary_rect, x, y))
            return UiUnreadBannerAction::notice_primary;
        if (scene.notice_secondary_bytes && ui_rect_contains(scene.notice_secondary_rect, x, y))
            return UiUnreadBannerAction::notice_secondary;
        return UiUnreadBannerAction::none;
    }
    if (scene.view.banner && scene.banner_motion.value >= 1 && ui_rect_contains(scene.banner, x, y))
        return ui_rect_contains(scene.banner_action, x, y) ? UiUnreadBannerAction::mark_read
                                                           : UiUnreadBannerAction::jump_to_unread;
    if (scene.view.jump && scene.pill_motion.value >= 1 && ui_rect_contains(scene.pill, x, y))
        return UiUnreadBannerAction::jump_to_present;
    return UiUnreadBannerAction::none;
}

bool ui_unread_banner_set_hover(UiUnreadBannerScene* scene, UiUnreadBannerAction action) noexcept {
    if (scene->hovered == action) return false;
    scene->hovered = action;
    ++scene->revision;
    return true;
}

bool ui_unread_banner_paint(const UiUnreadBannerScene& scene, const Theme& theme, PaintStream* paint) noexcept {
    if (!ui_unread_banner_visible(scene)) return true;
    UiPaint p{paint, theme};
    p.clip(scene.viewport);
    const auto& st = scene.style;
    if (scene.notice_motion.value > 0 && scene.notice_title_bytes) {
        const float level = scene.notice_motion.value;
        const auto r = scene.notice;
        const Color tone = ui_theme_color_alpha(scene.notice_warning ? theme.tokens.accent.warning : theme.tokens.emphasis.outline, level);
        p.use<banner_card>(r, theme, st.notice_radius, level)
            .rounded({r.left, r.top, r.left + 4, r.bottom}, tone, theme.scale.radius_xs)
            .icon(scene.notice_glyph < UiIcon::count ? scene.notice_glyph
                  : scene.notice_warning            ? UiIcon::shield_alert
                                                    : UiIcon::inbox,
                  scene.notice_icon, tone);
        const float busy = scene.notice_busy ? .5f : 1.f;
        const Color hover = ui_theme_color_alpha(theme.tokens.state.hover, level);
        if (scene.notice_primary_bytes) {
            const auto b = scene.notice_primary_rect;
            p.rounded(b, ui_theme_color_alpha(theme.tokens.emphasis.fill, level * busy), theme.scale.radius_sm);
            if (scene.hovered == UiUnreadBannerAction::notice_primary)
                p.rounded(b, hover, theme.scale.radius_sm);
        }
        if (scene.notice_secondary_bytes) {
            const auto b = scene.notice_secondary_rect;
            p.rounded(b, ui_theme_color_alpha(theme.tokens.fill.subtle, level * busy), theme.scale.radius_sm);
            if (scene.hovered == UiUnreadBannerAction::notice_secondary)
                p.rounded(b, hover, theme.scale.radius_sm);
        }
    }
    if (scene.banner_motion.value > 0 && scene.label_bytes) {
        const float level = scene.banner_motion.value;
        const auto r = scene.banner;
        // The unread bar is an emphasis fill: gradient-derived on gradient themes.
        const Color fill = ui_theme_color_alpha(theme.tokens.emphasis.fill, level);
        const Color text = ui_theme_color_alpha(theme.tokens.emphasis.text, level);
        const float icon_top = (r.top + r.bottom - st.icon) * .5f;
        const UiRect icon{scene.banner_action.right - 10 - st.icon, icon_top, scene.banner_action.right - 10,
                          icon_top + st.icon};
        // Square top edge tucks under the channel header; only the bottom is rounded.
        p.fill({r.left, r.top, r.right, r.top + st.banner_radius}, fill).rounded(r, fill, st.banner_radius);
        if (scene.hovered == UiUnreadBannerAction::mark_read)
            p.rounded({scene.banner_action.left, r.top, r.right, r.bottom}, {text.red, text.green, text.blue, .14f * level},
                      st.banner_radius);
        p.icon(UiIcon::check, icon, text);
    }
    if (scene.pill_motion.value > 0) {
        const float level = scene.pill_motion.value;
        const auto r = scene.pill;
        // The jump pill floats over the timeline: banner elevation material,
        // with the shared hover highlight above it.
        const float icon_top = (r.top + r.bottom - st.icon) * .5f;
#if defined(MAICORD_TOUCH_SHELL)
        // Touch: the arrow centred in a square of radius 12.
        const bool square = scene.touch;
        const float icon_left = square ? (r.left + r.right - st.icon) * .5f : r.right - 14 - st.icon;
        const UiRect icon{icon_left, icon_top, icon_left + st.icon, icon_top + st.icon};
#else
        constexpr bool square = false;
        const UiRect icon{r.right - 14 - st.icon, icon_top, r.right - 14, icon_top + st.icon};
#endif
        const auto radius = [&]() noexcept { return square ? 12.f : st.pill_radius; };
        p.use<banner_card>(r, theme, radius(), level);
        if (scene.hovered == UiUnreadBannerAction::jump_to_present)
            p.rounded(r, ui_theme_color_alpha(theme.tokens.state.hover, level), radius());
        p.icon(UiIcon::arrow_down, icon, ui_theme_color_alpha(theme.tokens.emphasis.outline, level));
    }
#if defined(MAICORD_TOUCH_SHELL)
    // Older messages loading: a spinner on a floating disc below the bars, as Android's pull-to-refresh indicator.
    // The disc is opaque: the rows do not show through it.
    if (scene.older_loading) {
        const float x = (scene.viewport.left + scene.viewport.right) * .5f,
                    top = maximum(maximum(scene.viewport.top, scene.banner_motion.value > 0 ? scene.banner.bottom : 0),
                                  scene.notice_motion.value > 0 ? scene.notice.bottom : 0) + 8;
        const UiRect disc{x - 20, top, x + 20, top + 40};
        Color fill = ui_surface_style(theme, UiElevation::banner).fill;
        fill.alpha = 1;
        p.rounded(disc, fill, 20)
            .use<ui_surface_paint>(disc, theme, UiElevation::banner, 20.f, nullptr, nullptr)
            .spinner(ui_rect_shrink(disc, 10), theme.text_secondary, scene.spinner_phase);
    }
#endif
    return p.end();
}

bool ui_unread_banner_text_output(const UiUnreadBannerScene& scene, const Theme& theme,
                                  UiTextOutput* output) noexcept {
    if (!ui_unread_banner_visible(scene)) return true;
    UiTextPen<UiTextClip::region> text{output, *scene.text_owner.manager, scene.viewport};
    const auto owner = scene.text_owner.handle;
    const auto& st = scene.style;
    if (scene.notice_motion.value > 0 && scene.notice_title_bytes) {
        const float level = scene.notice_motion.value;
        const float busy = scene.notice_busy ? .6f : 1.f;
        text.in(ui_rect_intersection(scene.viewport, scene.notice))(
            owner, {scene.notice_title, scene.notice_title_bytes}, scene.notice_title_rect,
            ui_theme_color_alpha(theme.text_primary, level), text_style_bold)(
            owner, {scene.notice_text, scene.notice_text_bytes}, scene.notice_text_rect,
            ui_theme_color_alpha(theme.text_secondary, level), text_style_subtext, ui_text_wrap)(
            owner, {scene.notice_primary, scene.notice_primary_bytes}, scene.notice_primary_rect,
            ui_theme_color_alpha(theme.tokens.emphasis.text, level * busy), text_style_subtext | text_style_bold,
            ui_text_center)(owner, {scene.notice_secondary, scene.notice_secondary_bytes}, scene.notice_secondary_rect,
                            ui_theme_color_alpha(theme.text_primary, level * busy), text_style_subtext | text_style_bold,
                            ui_text_center);
    }
    if (scene.banner_motion.value > 0 && scene.label_bytes) {
        const Color color = ui_theme_color_alpha(theme.tokens.emphasis.text, scene.banner_motion.value);
        const auto action = scene.banner_action;
        text(owner, {scene.label, scene.label_bytes}, scene.banner_label, color, text_style_subtext | text_style_bold);
        text(owner, kMarkRead, {action.left, action.top, action.right - 16 - st.icon, action.bottom}, color,
             text_style_subtext | text_style_bold, ui_text_end);
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (scene.pill_motion.value > 0 && !scene.touch) {
#else
    if (scene.pill_motion.value > 0) {
#endif
        const auto r = scene.pill;
        const float level = scene.pill_motion.value;
        const float action = minimum(st.pill_action, ui_rect_width(r) * .5f);
        text(owner, kOlderMessages, {r.left + 16, r.top, r.right - action - 8, r.bottom},
             ui_theme_color_alpha(theme.text_secondary, level), text_style_subtext);
        text(owner, kJumpPresent, {r.right - action, r.top, r.right - 18 - st.icon, r.bottom},
             ui_theme_color_alpha(theme.text_primary, level), text_style_subtext | text_style_bold, ui_text_end);
    }
    return text.ok();
}

} // namespace maicord
