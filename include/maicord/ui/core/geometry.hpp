#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

inline constexpr float kMaximumUiCoordinate = 1'048'576.0f;

struct UiPoint {
    float x;
    float y;
};

struct UiSize {
    float width;
    float height;
};

struct UiRect {
    float left;
    float top;
    float right;
    float bottom;
};

struct UiInsets {
    float left;
    float top;
    float right;
    float bottom;
};

// A NaN fails every compare, so the bounds alone reject it.
constexpr bool ui_coordinate_valid(float value) noexcept {
    return (value >= -kMaximumUiCoordinate) & (value <= kMaximumUiCoordinate);
}

constexpr bool ui_extent_valid(float value) noexcept {
    return (value >= 0.0f) & (value <= kMaximumUiCoordinate);
}

// The predicates below combine their checks with `&`, without early exits: the compiler then tests the values
// together, mostly with one vector compare.
constexpr bool ui_size_valid_or_empty(const UiSize& size) noexcept {
    return ui_extent_valid(size.width) & ui_extent_valid(size.height);
}

constexpr bool ui_size_valid(const UiSize& size) noexcept {
    return ui_size_valid_or_empty(size) & (size.width > 0.0f) & (size.height > 0.0f);
}

constexpr bool ui_insets_valid(const UiInsets& insets) noexcept {
    return ui_extent_valid(insets.left) & ui_extent_valid(insets.top) & ui_extent_valid(insets.right) &
           ui_extent_valid(insets.bottom);
}

constexpr float ui_rect_width(const UiRect& rectangle) noexcept { return rectangle.right - rectangle.left; }

constexpr float ui_rect_height(const UiRect& rectangle) noexcept {
    return rectangle.bottom - rectangle.top;
}

constexpr bool ui_rect_has_area(const UiRect& rectangle) noexcept {
    return (rectangle.right > rectangle.left) & (rectangle.bottom > rectangle.top);
}

constexpr bool ui_rect_contains(const UiRect& rectangle, float x, float y) noexcept {
    return (x >= rectangle.left) & (x < rectangle.right) & (y >= rectangle.top) & (y < rectangle.bottom);
}

constexpr bool ui_rect_valid_or_empty(const UiRect& rectangle) noexcept {
    // Valid ordered edges already imply finite, nonnegative extents.
    return ui_coordinate_valid(rectangle.left) & ui_coordinate_valid(rectangle.top) &
           ui_coordinate_valid(rectangle.right) & ui_coordinate_valid(rectangle.bottom) &
           (rectangle.right >= rectangle.left) & (rectangle.bottom >= rectangle.top) &
           (ui_rect_width(rectangle) <= kMaximumUiCoordinate) & (ui_rect_height(rectangle) <= kMaximumUiCoordinate);
}

constexpr bool ui_rect_valid(const UiRect& rectangle) noexcept {
    return ui_rect_valid_or_empty(rectangle) & ui_rect_has_area(rectangle);
}

// Every edge in range and the area positive; unlike ui_rect_valid it does not bound the extents.
constexpr bool ui_rect_usable(const UiRect& rectangle) noexcept {
    return ui_coordinate_valid(rectangle.left) & ui_coordinate_valid(rectangle.top) &
           ui_coordinate_valid(rectangle.right) & ui_coordinate_valid(rectangle.bottom) & ui_rect_has_area(rectangle);
}

// The nearest device pixel of a DIP coordinate at a positive, valid pixel_scale (dpi / 96).
constexpr float ui_snap_to_pixel(float dip, float pixel_scale) noexcept {
    const float pixels = dip * pixel_scale;
    return static_cast<float>(static_cast<i64>(pixels + (pixels < 0 ? -.5f : .5f))) / pixel_scale;
}

// The point is in range and inside `rectangle`.
constexpr bool ui_rect_hit(const UiRect& rectangle, UiPoint point) noexcept {
    return ui_coordinate_valid(point.x) & ui_coordinate_valid(point.y) & ui_rect_contains(rectangle, point.x, point.y);
}

// `inner` lies within `outer` (an empty or inverted rectangle included, as the edges compare).
constexpr bool ui_rect_covers(const UiRect& outer, const UiRect& inner) noexcept {
    return (inner.left >= outer.left) & (inner.top >= outer.top) & (inner.right <= outer.right) &
           (inner.bottom <= outer.bottom);
}

constexpr bool ui_rect_equal(const UiRect& left, const UiRect& right) noexcept {
    return (left.left == right.left) & (left.top == right.top) & (left.right == right.right) &
           (left.bottom == right.bottom);
}

// Every edge moved inward by its inset (outward when negative). An edge that crosses its opposite stops on it, as
// `right < left ? left : right` does. The four edges are one vector, and one compare chooses both far edges.
inline UiRect ui_rect_inset(const UiRect& rectangle, const UiInsets& insets) noexcept {
    typedef float Floats __attribute__((__vector_size__(16)));
    static_assert(sizeof(UiRect) == sizeof(Floats) && sizeof(UiInsets) == sizeof(Floats));
    Floats edges;
    Floats amounts;
    __builtin_memcpy(&edges, &rectangle, sizeof(edges));
    __builtin_memcpy(&amounts, &insets, sizeof(amounts));
    const Floats moved = __builtin_shufflevector(edges + amounts, edges - amounts, 0, 1, 6, 7);
    const Floats starts = __builtin_shufflevector(moved, moved, 0, 1, 0, 1);
    const Floats out = __builtin_shufflevector(moved, starts > moved ? starts : moved, 0, 1, 6, 7);
    UiRect result;
    __builtin_memcpy(&result, &out, sizeof(result));
    return result;
}
UiRect ui_rect_intersection(const UiRect& left, const UiRect& right) noexcept;
// ui_rect_has_area(ui_rect_intersection(left, right)) in one call.
__declspec(noinline) bool ui_rect_intersects(const UiRect& left, const UiRect& right) noexcept;
// Unclamped intersection: right < left or bottom < top when the rectangles
// are disjoint (ui_rect_intersection clamps to an empty rectangle instead).
UiRect ui_rect_overlap(const UiRect& a, const UiRect& b) noexcept;
// Every edge moved inward by amount (outward when negative); unclamped.
UiRect ui_rect_shrink(const UiRect& rectangle, float amount) noexcept;
UiRect ui_rect_lerp(const UiRect& from, const UiRect& to, float t) noexcept;
// A square of side `extent` centred on the rectangle's centre.
inline UiRect ui_rect_centered(const UiRect& r, float extent) noexcept {
    const float x = (r.left + r.right) * .5f, y = (r.top + r.bottom) * .5f;
    return {x - extent * .5f, y - extent * .5f, x + extent * .5f, y + extent * .5f};
}
inline UiRect ui_rect_centered_square(const UiRect& r) noexcept {
    const float extent = minimum(ui_rect_width(r), ui_rect_height(r));
    const float x = (r.left + r.right - extent) * .5f, y = (r.top + r.bottom - extent) * .5f;
    return {x, y, x + extent, y + extent};
}

} // namespace maicord
