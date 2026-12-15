#include "maicord/ui/widgets/in_app_notice.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"

// Only the touch shell shows it (Android, and the tests): the desktop client compiles nothing of it.
#if defined(MAICORD_TOUCH_SHELL)
namespace maicord {
namespace {
constexpr u64 kMeasureSource = 0x4e4f5449434555ull; // "NOTICEU"
constexpr u32 kAuthorStyle = kTextStyleSizeCodeMd | text_style_bold, kPreviewStyle = kTextStyleSizeCodeMd;
// The spring back after a short drag: damping 10, stiffness 100, mass 1 (a damping ratio of .5).
constexpr float kSettleRatio = .5f, kSettleStiffness = 100;
constexpr Utf8View kSeparator = utf8_literal("\xC2\xB7"); // "·"

// CSS cubic-bezier(x1, y1, x2, y2) at progress x: Newton's method on x(t), then bisection (WebKit's UnitBezier).
float cubic_bezier(float x1, float y1, float x2, float y2, float x) noexcept {
    const float cx = 3 * x1, bx = 3 * (x2 - x1) - cx, ax = 1 - cx - bx;
    const float cy = 3 * y1, by = 3 * (y2 - y1) - cy, ay = 1 - cy - by;
    const auto sample_x = [&](float t) noexcept { return ((ax * t + bx) * t + cx) * t; };
    float t = x;
    for (u32 i = 0; i < 8; ++i) {
        const float error = sample_x(t) - x;
        const float slope = (3 * ax * t + 2 * bx) * t + cx;
        if ((error < 0 ? -error : error) < 1e-5f) return ((ay * t + by) * t + cy) * t;
        if ((slope < 0 ? -slope : slope) < 1e-6f) break;
        t -= error / slope;
    }
    float low = 0, high = 1;
    t = x;
    for (u32 i = 0; i < 24; ++i) {
        const float value = sample_x(t);
        if (value < x) low = t;
        else high = t;
        t = (low + high) * .5f;
    }
    return ((ay * t + by) * t + cy) * t;
}

// Reanimated's withTiming default: Easing.inOut(Easing.quad).
float in_out_quad(float t) noexcept { return t < .5f ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t); }

bool active(UiInAppNoticePhase phase) noexcept { return phase != UiInAppNoticePhase::idle; }

// The countdown spent at now (stopped while a finger drags the card).
u32 spent(const UiInAppNoticeScene& s, u64 now) noexcept {
    const u64 running = s.countdown_started_ms && now > s.countdown_started_ms ? now - s.countdown_started_ms : 0;
    const u64 total = s.countdown_spent_ms + running;
    return total < kUiInAppNoticeHoldMs ? static_cast<u32>(total) : kUiInAppNoticeHoldMs;
}

// The card was dropped by its channel or a tap, or its time ran out (or none showed): the next one enters.
void next(UiInAppNoticeScene* s) noexcept {
    const bool more = s->waiting_count != 0;
    if (more) {
        s->current = s->waiting[0];
        for (u32 i = 1; i < s->waiting_count; ++i) s->waiting[i - 1] = s->waiting[i];
        reset_value(&s->waiting[--s->waiting_count]);
        ++s->serial;
    } else {
        reset_value(&s->current);
    }
    s->phase = more ? UiInAppNoticePhase::entering : UiInAppNoticePhase::idle;
    s->phase_started_ms = s->countdown_started_ms = 0;
    s->countdown_spent_ms = 0;
    s->offset = s->velocity = 0;
    s->pressed = false;
    ++s->revision;
}

// The text's width and lines; `line` gets the height of a line as drawn (at least Discord's 20).
UiSize measure(UiTextMeasureCache* cache, Utf8View text, u32 style, float width, bool single, u16 item,
               float* line = nullptr) noexcept {
    // Without a cache (tests, an account UI not ready): 8 DIPs a byte, 20 a line.
    const float estimate = 8 * static_cast<float>(text.bytes);
    UiSize size{minimum(width, estimate), kUiInAppNoticeLine * (single || estimate <= width ? 1.f : 2.f)};
    if (line) *line = kUiInAppNoticeLine;
    if (!cache || !text.bytes) return text.bytes ? size : UiSize{};
    const TextStyleSpan span{0, text.bytes, style};
    UiTextMeasureValue value{};
    if (ui_text_measure_cache_measure(
            cache,
            {{kMeasureSource, hash64_words(kHash64Seed, text.data, text.bytes), 0, static_cast<u16>(style), item},
             text,
             {&span, 1},
             {width, 4096},
             single},
            &value)
            .ok() &&
        value.line_count) {
        size = {minimum(value.size.width, width), kUiInAppNoticeLine * static_cast<float>(value.line_count)};
        if (line)
            *line = maximum(kUiInAppNoticeLine, value.size.height / static_cast<float>(value.line_count));
    }
    return size;
}

void measure_card(UiInAppNoticeScene* s, const UiInAppNoticeEnvironment& env, float text_width) noexcept {
    const auto& e = s->current;
    s->author_width = measure(env.measure, {e.author, e.author_bytes}, kAuthorStyle, text_width, true, 0).width;
    s->separator_width =
        e.location_bytes ? measure(env.measure, kSeparator, kAuthorStyle, text_width, true, 1).width : 0;
    const UiSize preview = measure(env.measure, {e.preview, e.preview_bytes}, kPreviewStyle, text_width, false, 2,
                                   &s->preview_line);
    s->preview_lines = preview.height > kUiInAppNoticeLine ? 2 : e.preview_bytes ? 1 : 0;
    s->measured_serial = s->serial;
}

void place(UiInAppNoticeScene* s, const UiInAppNoticeEnvironment& env) noexcept {
    const UiRect v = env.viewport;
    const float left = v.left + env.safe.left + kUiInAppNoticeMargin,
                right = v.right - env.safe.right - kUiInAppNoticeMargin;
    const float width = maximum(1.f, minimum(kUiInAppNoticeMaximumWidth, right - left));
    const float text_width =
        maximum(1.f, width - kUiInAppNoticePadding * 2 - kUiInAppNoticeAvatar - kUiInAppNoticeGap);
    if (s->measured_serial != s->serial || ui_rect_width(s->viewport) != ui_rect_width(v))
        measure_card(s, env, text_width);
    const float content = maximum(kUiInAppNoticeAvatar,
                                  kUiInAppNoticeLine + s->preview_line * static_cast<float>(s->preview_lines));
    const float height = minimum(kUiInAppNoticeMaximumHeight, content + kUiInAppNoticePadding * 2);
    const float x = (left + right - width) * .5f, top = v.top + env.safe.top + kUiInAppNoticeTop;
    const UiRect card{x, top, x + width, top + height};
    const float inner = card.top + kUiInAppNoticePadding, text_left = card.left + kUiInAppNoticePadding +
                                                                   kUiInAppNoticeAvatar + kUiInAppNoticeGap;
    const float text_right = card.right - kUiInAppNoticePadding;
    if (!ui_rect_equal(card, s->card)) ++s->revision;
    s->card = card;
    s->avatar = {card.left + kUiInAppNoticePadding, inner, card.left + kUiInAppNoticePadding + kUiInAppNoticeAvatar,
                 inner + kUiInAppNoticeAvatar};
    // The header: the author (2 to its right), the row's gap of 8, then "·" between margins of 2, a gap of 2 and the
    // location, which takes what is left of the line.
    const float line = inner + kUiInAppNoticeLine;
    s->author = {text_left, inner, minimum(text_right, text_left + s->author_width), line};
    const float dot = s->author.right + 2 + kUiInAppNoticeGap + 2;
    s->separator = s->current.location_bytes && dot + s->separator_width < text_right
                       ? UiRect{dot, inner, dot + s->separator_width, line}
                       : UiRect{};
    s->location = ui_rect_has_area(s->separator) && s->separator.right + 4 < text_right
                      ? UiRect{s->separator.right + 4, inner, text_right, line}
                      : UiRect{};
    s->preview = s->preview_lines
                     ? UiRect{text_left, line, text_right,
                              minimum(card.bottom - kUiInAppNoticePadding,
                                      line + s->preview_line * static_cast<float>(s->preview_lines))}
                     : UiRect{};
    s->bar = {card.left, card.bottom - kUiInAppNoticeBar, card.left + width * s->countdown, card.bottom};
    s->viewport = v;
}

} // namespace

bool ui_in_app_notice_push(UiInAppNoticeScene* s, const UiInAppNoticeEntry& entry) noexcept {
    if (!entry.channel_id || !entry.author_bytes) return false;
    // A full queue evicts its oldest card; an empty scene shows it at once (nothing waits while none shows).
    if (s->waiting_count == kUiInAppNoticeQueueCapacity) {
        for (u32 i = 1; i < s->waiting_count; ++i) s->waiting[i - 1] = s->waiting[i];
        --s->waiting_count;
    }
    s->waiting[s->waiting_count++] = entry;
    if (!active(s->phase)) next(s);
    return true;
}

bool ui_in_app_notice_drop_channel(UiInAppNoticeScene* s, u64 channel_id) noexcept {
    bool dropped = false;
    u32 kept = 0;
    for (u32 i = 0; i < s->waiting_count; ++i) {
        if (s->waiting[i].channel_id == channel_id) {
            dropped = true;
            continue;
        }
        s->waiting[kept++] = s->waiting[i];
    }
    for (u32 i = kept; i < s->waiting_count; ++i) reset_value(&s->waiting[i]);
    s->waiting_count = static_cast<u8>(kept);
    if (active(s->phase) && s->current.channel_id == channel_id) {
        next(s);
        dropped = true;
    }
    return dropped;
}

bool ui_in_app_notice_bind_text_owner(UiInAppNoticeScene* s, UiWidgetReference owner) noexcept {
    if (!ui_widget_reference_resolve(owner)) return false;
    s->text_owner = owner;
    return true;
}

bool ui_in_app_notice_update(UiInAppNoticeScene* s, u64 now, const UiInAppNoticeEnvironment& env) noexcept {
    now = now ? now : 1;
    const u32 revision = s->revision;
    const float opacity = s->opacity, scale = s->scale, shift = s->shift, countdown = s->countdown;
    // Bounded: each pass either settles a phase or ends a card.
    for (u32 step = 0; step < 2 * (kUiInAppNoticeQueueCapacity + 1) && active(s->phase); ++step) {
        if (!s->phase_started_ms) {
            s->phase_started_ms = now;
            if (s->phase == UiInAppNoticePhase::entering) s->countdown_started_ms = now;
        }
        const u64 elapsed = now - s->phase_started_ms;
        if (s->phase == UiInAppNoticePhase::throwing) {
            if (env.animate && elapsed < kUiInAppNoticeThrowMs) break;
            next(s);
            continue;
        }
        if (s->phase != UiInAppNoticePhase::dragging && spent(*s, now) >= kUiInAppNoticeHoldMs) {
            next(s);
            continue;
        }
        if (s->phase == UiInAppNoticePhase::entering && (!env.animate || elapsed >= kUiInAppNoticeEnterMs))
            s->phase = UiInAppNoticePhase::shown;
        if (s->phase == UiInAppNoticePhase::settling) {
            // The damped spring x'' = -k x - c x' toward 0, stepped at 4 ms.
            const float c = 2 * kSettleRatio * __builtin_sqrtf(kSettleStiffness);
            u64 t = s->offset_time_ms ? s->offset_time_ms : now;
            while (env.animate && t + 4 <= now) {
                s->velocity += (-kSettleStiffness * s->offset - c * s->velocity) * .004f;
                s->offset = minimum(0.f, s->offset + s->velocity * .004f);
                t += 4;
            }
            s->offset_time_ms = t;
            if (!env.animate || (s->offset > -.5f && absolute_value(s->velocity) < 31.25f)) {
                s->offset = s->velocity = 0;
                s->phase = UiInAppNoticePhase::shown;
            }
        }
        break;
    }
    if (!active(s->phase) || !ui_rect_has_area(env.viewport)) {
        if (ui_rect_has_area(s->card)) ++s->revision;
        s->card = s->avatar = s->author = s->separator = s->location = s->preview = s->bar = {};
        s->opacity = s->scale = s->shift = s->countdown = 0;
        s->viewport = env.viewport;
        return s->revision != revision || s->opacity != opacity;
    }
    float enter = 1;
    if (s->phase == UiInAppNoticePhase::entering)
        enter = cubic_bezier(.16f, 1, .3f, 1,
                             clamp_unit(static_cast<float>(now - s->phase_started_ms) / kUiInAppNoticeEnterMs));
    if (s->phase == UiInAppNoticePhase::throwing)
        s->offset = s->throw_from + (-kUiInAppNoticeTravel - s->throw_from) *
                                        in_out_quad(clamp_unit(static_cast<float>(now - s->phase_started_ms) /
                                                            kUiInAppNoticeThrowMs));
    // Over the travel the drag scales the card 1 -> .3 and fades it 1 -> 0.
    const float travel = clamp_unit(-s->offset / kUiInAppNoticeTravel);
    s->opacity = enter * (1 - travel);
    s->scale = enter * (1 - .7f * travel) * (s->pressed ? .95f : 1);
    s->shift = s->offset;
    s->countdown = 1 - static_cast<float>(spent(*s, now)) / kUiInAppNoticeHoldMs;
    place(s, env);
    return s->revision != revision || s->opacity != opacity || s->scale != scale || s->shift != shift ||
           s->countdown != countdown;
}

u64 ui_in_app_notice_next_wake(const UiInAppNoticeScene& s, u64 now) noexcept {
    switch (s.phase) {
    case UiInAppNoticePhase::idle:
    case UiInAppNoticePhase::dragging: // the finger moves a dragged one
        return 0;
    default: return now;
    }
}

bool ui_in_app_notice_visible(const UiInAppNoticeScene& s) noexcept {
    return active(s.phase) && ui_rect_has_area(s.card) && s.opacity > 0 &&
           ui_widget_reference_resolve(s.text_owner);
}

bool ui_in_app_notice_hit(const UiInAppNoticeScene& s, float x, float y) noexcept {
    return active(s.phase) && s.phase != UiInAppNoticePhase::throwing && x >= s.card.left && x < s.card.right &&
           y >= s.card.top + s.shift && y < s.card.bottom + s.shift;
}

void ui_in_app_notice_press(UiInAppNoticeScene* s, bool pressed) noexcept {
    if (active(s->phase)) s->pressed = pressed;
}

void ui_in_app_notice_drag(UiInAppNoticeScene* s, float dy, u64 now) noexcept {
    if (!active(s->phase) || s->phase == UiInAppNoticePhase::throwing) return;
    if (s->phase != UiInAppNoticePhase::dragging) {
        s->countdown_spent_ms = spent(*s, now);
        s->countdown_started_ms = 0;
        s->phase = UiInAppNoticePhase::dragging;
        s->phase_started_ms = now;
    }
    s->pressed = false;
    s->offset = minimum(0.f, s->offset + dy);
    s->velocity = 0;
}

void ui_in_app_notice_release(UiInAppNoticeScene* s, float vy, u64 now) noexcept {
    if (s->phase != UiInAppNoticePhase::dragging) return;
    const float speed = vy < 0 ? -vy : vy;
    if (-s->offset >= kUiInAppNoticeThrowDistance || (vy < 0 && speed >= kUiInAppNoticeThrowVelocity)) {
        s->phase = UiInAppNoticePhase::throwing;
        s->throw_from = s->offset;
    } else {
        // It springs back from the release's velocity, and the countdown goes on from where it stopped.
        s->phase = UiInAppNoticePhase::settling;
        s->velocity = vy;
        s->offset_time_ms = now;
        s->countdown_started_ms = now;
    }
    s->phase_started_ms = now;
}

bool ui_in_app_notice_take(UiInAppNoticeScene* s, UiInAppNoticeEntry* entry) noexcept {
    if (!active(s->phase) || s->phase == UiInAppNoticePhase::throwing) return false;
    *entry = s->current;
    next(s);
    return true;
}

bool ui_in_app_notice_paint(const UiInAppNoticeScene& s, const Theme& theme, PaintStream* paint) noexcept {
    if (!ui_in_app_notice_visible(s)) return true;
    const UiRect r = s.card;
    const UiSurfaceStyle style = ui_surface_style(theme, UiElevation::popover);
    // The avatar's placeholder circle: the renderer puts the avatar over it once it is resident.
    bool ok = paint_stream_push_clip(paint, s.viewport) &&
              ui_surface_shadow_paint(paint, r, theme, UiElevation::popover, kUiInAppNoticeRadius) &&
              ui_surface_paint_material(paint, r, theme, style, kUiInAppNoticeRadius, style.fill,
                                        theme.tokens.border.outline, 1) &&
              paint_stream_push_rounded(paint, s.avatar, theme.avatar_placeholder, kUiInAppNoticeAvatar * .5f);
    // The countdown along the card's foot, through a clip of its own (the stream's second from here, which the
    // renderer narrows each frame): its left end keeps the card's corner, its right end slides left.
    ok = ok && paint_stream_push_clip(paint, s.bar) &&
         paint_stream_push_rounded(paint, r, theme.tokens.accent.brand, kUiInAppNoticeRadius) &&
         paint_stream_pop_clip(paint);
    return ok && paint_stream_pop_clip(paint);
}

bool ui_in_app_notice_text_output(const UiInAppNoticeScene& s, const Theme& theme, UiTextOutput* output) noexcept {
    if (!ui_in_app_notice_visible(s)) return true;
    const auto& e = s.current;
    const auto text = [&](Utf8View value, const UiRect& rectangle, Color color, u32 style, TextWrapping wrapping) {
        return !ui_rect_has_area(rectangle) || !value.bytes ||
               ui_text_output_push(output, {value, s.text_owner, rectangle, s.viewport, color, style,
                                            UiTextAlignment::start, UiTextAlignment::start, wrapping,
                                            TextOverflow::ellipsis});
    };
    return text({e.author, e.author_bytes}, s.author, theme.tokens.text.normal, kAuthorStyle, TextWrapping::no_wrap) &&
           text(kSeparator, s.separator, theme.tokens.text.muted, kAuthorStyle, TextWrapping::no_wrap) &&
           text({e.location, e.location_bytes}, s.location, theme.tokens.text.muted, kAuthorStyle,
                TextWrapping::no_wrap) &&
           text({e.preview, e.preview_bytes}, s.preview, theme.tokens.text.normal, kPreviewStyle,
                TextWrapping::wrap);
}

void ui_in_app_notice_clear(UiInAppNoticeScene* s) noexcept {
    const auto owner = s->text_owner;
    const u32 serial = s->serial, revision = s->revision + 1;
    reset_value(s);
    s->text_owner = owner;
    s->serial = serial;
    s->revision = revision;
}

} // namespace maicord
#endif
