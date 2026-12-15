#pragma once
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"

namespace maicord::ui_control_keys {
// The keys of a media control row (audio_controls.cpp, video_controls.cpp). Previous and next move the focus through
// `order` to the next enabled control (from an end when no control in it has the focus); activate presses a focused
// button; home, end, decrease and increase set a focused range, in steps of step(focus). find(projection, id) gives a
// control's descriptor or null; act(projection, id, value, out) asks for a control's action.
template <class Kind, class Projection, class Control, class Key, class Action, class Find, class Act, class Step>
bool key(const Projection& projection, Key key, Control* focus, Action* out, ConstSlice<Control> order, Find find,
         Act act, Step step) noexcept {
    const u32 count = order.count;
    if (key == Key::previous || key == Key::next) {
        u32 cursor = count;
        for (u32 i = 0; i < count; ++i)
            if (order[i] == *focus) cursor = i;
        for (u32 i = 0; i < count; ++i) {
            cursor = cursor == count ? (key == Key::next ? 0 : count - 1)
                                     : (key == Key::next ? (cursor + 1) % count : (cursor + count - 1) % count);
            const auto* descriptor = find(projection, order[cursor]);
            if (descriptor && descriptor->enabled) {
                *focus = order[cursor];
                if (out) reset_value(out);
                return true;
            }
        }
        *focus = Control::none;
        return false;
    }
    const auto* descriptor = find(projection, *focus);
    if (!descriptor || !descriptor->enabled) return false;
    if (key == Key::activate)
        return descriptor->kind == Kind::button && act(projection, *focus, descriptor->value, out);
    if (descriptor->kind != Kind::range) return false;
    u32 value = descriptor->value;
    const u32 delta = step(*focus);
    if (key == Key::home) value = 0;
    else if (key == Key::end) value = descriptor->maximum;
    else if (key == Key::decrease) value = value > delta ? value - delta : 0;
    else if (key == Key::increase) value = minimum(value + delta, descriptor->maximum);
    else return false;
    return act(projection, *focus, value, out);
}
} // namespace maicord::ui_control_keys
