#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"

namespace maicord {
namespace {
constexpr float kTrackInset = 5, kMarkLabelHalf = 28;
// A hovered, dragged or focused slider grows its grabber and bar about their
// centres; hit-testing keeps the resting geometry.
UiSliderGeometry active(const UiSettingsTokens& tokens, UiSliderGeometry g, UiControlState state) noexcept {
    if (!state.enabled || !(state.hovered || state.pressed || state.focused)) return g;
    const float grow = tokens.metric.slider_grabber_grow * .5f, thicken = tokens.metric.slider_bar_grow * .5f;
    g.grabber = {g.grabber.left - grow, g.grabber.top - grow, g.grabber.right + grow, g.grabber.bottom + grow};
    g.bar.top -= thicken, g.bar.bottom += thicken;
    g.fill.top = g.bar.top, g.fill.bottom = g.bar.bottom;
    return g;
}
bool paint_grabber(PaintStream* paint, const UiSettingsTokens& tokens, const UiRect& grabber, float alpha,
                   bool focused) noexcept {
    const auto& c = tokens.color;
    const float radius = ui_rect_width(grabber) * .5f;
    return paint_stream_push_shadow(paint, grabber, {0, 0, 0, .14f * alpha / 3}, radius, 2.f / 3, 3, 1) &&
           paint_stream_push_rounded_border(paint, grabber, ui_settings_color_alpha(c.thumb, alpha),
                                            ui_settings_color_alpha(c.border_normal, alpha), radius, 1) &&
           (!focused || ui_settings_focus_paint(paint, tokens, grabber, radius));
}
} // namespace

float ui_slider_height(const UiSettingsLayoutTokens& tokens, bool marks) noexcept {
    return 24 + (marks ? tokens.metric.slider_mark_height : 0);
}

float ui_slider_position(const UiSliderGeometry& geometry, u32 count, u32 index) noexcept {
    if (count < 2) return geometry.track_left;
    const float fraction = static_cast<float>(minimum(index, count - 1)) / static_cast<float>(count - 1);
    return geometry.track_left + (geometry.track_right - geometry.track_left) * fraction;
}

UiSliderGeometry ui_slider_geometry(const UiSettingsLayoutTokens& tokens, const UiRect& bounds, u32 count, u32 index,
                                    bool marks) noexcept {
    UiSliderGeometry g{};
    g.bounds = bounds;
    g.marks = marks;
    const float grabber = tokens.metric.slider_grabber, bar = tokens.metric.slider_bar;
    g.track_left = bounds.left + grabber * .5f;
    g.track_right = bounds.right - grabber * .5f;
    const float middle = bounds.top + (marks ? tokens.metric.slider_mark_height : 0) + 12;
    g.bar = {bounds.left + kTrackInset, middle - bar * .5f, bounds.right - kTrackInset, middle + bar * .5f};
    const float x = ui_slider_position(g, count, index);
    g.fill = {g.bar.left, g.bar.top, x, g.bar.bottom};
    g.grabber = {x - grabber * .5f, middle - grabber * .5f, x + grabber * .5f, middle + grabber * .5f};
    return g;
}

u32 ui_slider_index_at(const UiSliderGeometry& geometry, u32 count, float x) noexcept {
    if (count < 2 || !(geometry.track_right > geometry.track_left)) return 0;
    float fraction = (x - geometry.track_left) / (geometry.track_right - geometry.track_left);
    fraction = fraction < 0 ? 0 : fraction > 1 ? 1 : fraction;
    return static_cast<u32>(fraction * static_cast<float>(count - 1) + .5f);
}

u32 ui_slider_page_step(u32 count) noexcept {
    const u32 range = count ? count - 1 : 0;
    return maximum(1u, (range + 5) / 10);
}

float ui_slider_grab_offset(const UiRect& grabber, float x, float y) noexcept {
    return ui_rect_contains(grabber, x, y) ? x - (grabber.left + grabber.right) * .5f : 0.f;
}

UiRect ui_slider_mark_label(const UiSettingsLayoutTokens& tokens, const UiSliderGeometry& geometry, u32 count,
                            u32 index) noexcept {
    const float x = ui_slider_position(geometry, count, index);
    return {x - kMarkLabelHalf, geometry.bounds.top, x + kMarkLabelHalf,
            geometry.bounds.top + tokens.metric.slider_mark_height - 6};
}

namespace {
// The mark labels' text spans: centred on their marks, each at most its label box wide.
struct MarkLabelSpans {
    const UiSliderGeometry& geometry;
    const float* widths;
    u32 count;
    float gap;
    // Whether labels a and b (a < b) keep the gap between them.
    bool apart(u32 a, u32 b) const noexcept {
        const float right = ui_slider_position(geometry, count, a) + minimum(widths[a] * .5f, kMarkLabelHalf);
        const float left = ui_slider_position(geometry, count, b) - minimum(widths[b] * .5f, kMarkLabelHalf);
        return right + gap <= left;
    }
    bool fits(u32 shown) const noexcept {
        for (u32 i = 0, previous = count; i < count; ++i) {
            if (!((shown >> i) & 1u)) continue;
            if (previous < count && !apart(previous, i)) return false;
            previous = i;
        }
        return true;
    }
};
} // namespace

u32 ui_slider_mark_labels(const UiSettingsLayoutTokens& tokens, const UiSliderGeometry& geometry, u32 count,
                          u32 selected, const float* widths) noexcept {
    const u32 all = count >= 32 ? ~0u : (1u << count) - 1;
    const MarkLabelSpans spans{geometry, widths, count, tokens.metric.slider_label_gap};
    if (count < 3 || spans.fits(all)) return all;
    // The ends and the selected label stay; the selected one wins over an end it would touch.
    const u32 last = count - 1;
    u32 fixed = 1u | (1u << last);
    if (selected > 0 && selected < last) {
        fixed |= 1u << selected;
        if (!spans.apart(0, selected)) fixed &= ~1u;
        if (!spans.apart(selected, last)) fixed &= ~(1u << last);
    }
    // Then every step-th of the others, the first step whose labels fit, without those that would touch a fixed one.
    for (u32 step = 2; step < last; ++step) {
        u32 shown = fixed;
        for (u32 i = step; i < last; i += step) {
            bool clear = !((fixed >> i) & 1u);
            for (u32 j = 0; clear && j < count; ++j)
                if ((fixed >> j) & 1u) clear = j < i ? spans.apart(j, i) : spans.apart(i, j);
            if (clear) shown |= 1u << i;
        }
        if (spans.fits(shown)) return shown;
    }
    return fixed;
}

bool ui_slider_paint(PaintStream* paint, const UiSettingsTokens& tokens, const UiSliderGeometry& resting, u32 count,
                     u32 default_index, UiControlState state) noexcept {
    const auto g = active(tokens, resting, state);
    const auto& c = tokens.color;
    const float alpha = state.enabled ? 1.f : tokens.disabled_alpha;
    const float bar_radius = ui_rect_height(g.bar) * .5f;
    const Color fill = c.brand;
    bool ok = paint_stream_push_rounded(paint, g.bar, ui_settings_color_alpha(c.slider_track, alpha), bar_radius) &&
              (ui_rect_width(g.fill) <= 0 ||
               paint_stream_push_rounded(paint, g.fill, ui_settings_color_alpha(fill, alpha), bar_radius));
    // Stop marks span the control row centred on the resting bar, over the
    // track and under the grabber.
    if (ok && g.marks && count >= 2 && count <= 32) {
        const float top = resting.bounds.top + tokens.metric.slider_mark_height;
        const float bottom = resting.bar.top + resting.bar.bottom - top;
        for (u32 i = 0; ok && i < count; ++i) {
            const float x = ui_slider_position(g, count, i);
            const Color tick = i == default_index ? c.positive : c.slider_track;
            ok = paint_stream_push_rounded(paint, x - 1, top, x + 1, bottom, ui_settings_color_alpha(tick, alpha),
                                           1);
        }
    }
    return ok && paint_grabber(paint, tokens, g.grabber, alpha, state.focused);
}

bool ui_slider_meter_paint(PaintStream* paint, const UiSettingsTokens& tokens, const UiSliderGeometry& resting,
                           u32 count, u32 level, UiControlState state) noexcept {
    const auto g = active(tokens, resting, state);
    const auto& c = tokens.color;
    const float alpha = state.enabled ? 1.f : tokens.disabled_alpha;
    const float radius = ui_rect_height(g.bar) * .5f;
    const float thumb = (g.grabber.left + g.grabber.right) * .5f;
    const float lit = maximum(g.bar.left, minimum(g.bar.right, ui_slider_position(g, count, level)));
    const float quiet = minimum(lit, thumb);
    Color faint = c.positive;
    faint.alpha *= .35f * alpha;
    bool ok = paint_stream_push_rounded(paint, g.bar, ui_settings_color_alpha(c.slider_track, alpha), radius) &&
              (quiet <= g.bar.left ||
               paint_stream_push_rounded(paint, g.bar.left, g.bar.top, quiet, g.bar.bottom, faint, radius)) &&
              (lit <= thumb || paint_stream_push_rounded(paint, thumb, g.bar.top, lit, g.bar.bottom,
                                                         ui_settings_color_alpha(c.positive, alpha), radius));
    return ok && paint_grabber(paint, tokens, g.grabber, alpha, state.focused);
}

} // namespace maicord
