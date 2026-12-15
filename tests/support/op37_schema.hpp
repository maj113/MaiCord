#pragma once
#include "maicord/core/base.hpp"

namespace maicord {
namespace op37_schema {
// The op 37 schema: {"op":37,"d":{"subscriptions":{guild:entry,...}}}, each entry the fields of Discord's
// GuildSubscriptions.get (discord.py-self BaseGuildSubscribePayload): typing, threads, activities and member_updates
// booleans, members and thread_member_lists arrays of string snowflakes, and channels, a map of string snowflakes to
// one or more ascending 100-row blocks [k*100,k*100+99], as the official client's subscribeChannelDimensions writes
// them (MINIMUM_RANGE 100). A channel with no range ([]) is not in it: the Gateway closes with 4002 on one.
struct Cursor {
    const char* at;
    const char* end;
};
inline bool take(Cursor& c, const char* text) noexcept {
    const char* at = c.at;
    for (; *text; ++text, ++at)
        if (at == c.end || *at != *text) return false;
    c.at = at;
    return true;
}
inline bool number(Cursor& c, u64* value) noexcept {
    u32 digits = 0;
    for (*value = 0; c.at != c.end && *c.at >= '0' && *c.at <= '9' && digits < 20; ++c.at, ++digits)
        *value = *value * 10 + static_cast<u64>(*c.at - '0');
    return digits != 0;
}
inline bool snowflake(Cursor& c) noexcept {
    u64 value = 0;
    return take(c, "\"") && c.at != c.end && *c.at != '0' && number(c, &value) && take(c, "\"");
}
template <typename Item> bool list(Cursor& c, char open, char close, bool required, Item item) noexcept {
    const char opening[] = {open, 0}, closing[] = {close, 0};
    if (!take(c, opening)) return false;
    if (!required && take(c, closing)) return true;
    do {
        if (!item(c)) return false;
    } while (take(c, ","));
    return take(c, closing);
}
inline bool ranges(Cursor& c) noexcept {
    u64 next = 0;
    return list(c, '[', ']', true, [&](Cursor& r) noexcept {
        u64 first = 0, last = 0;
        const bool block = take(r, "[") && number(r, &first) && take(r, ",") && number(r, &last) && take(r, "]") &&
                           first % 100 == 0 && last == first + 99 && first >= next;
        next = last + 1;
        return block;
    });
}
inline bool entry(Cursor& c) noexcept {
    static constexpr const char* kKeys[] = {"\"typing\":", "\"threads\":", "\"activities\":", "\"member_updates\":",
                                            "\"members\":", "\"thread_member_lists\":", "\"channels\":"};
    u32 seen = 0;
    return list(c, '{', '}', true, [&](Cursor& f) noexcept {
        u32 key = 0;
        while (key < 7 && !take(f, kKeys[key])) ++key;
        if (key == 7 || (seen & (1u << key))) return false;
        seen |= 1u << key;
        if (key < 4) return take(f, "true") || take(f, "false");
        if (key < 6) return list(f, '[', ']', false, snowflake);
        return list(f, '{', '}', false, [](Cursor& m) noexcept { return snowflake(m) && take(m, ":") && ranges(m); });
    });
}
} // namespace op37_schema

// True when `frame` is one op 37 frame of the schema above, and nothing else.
inline bool op37_schema_valid(const void* frame, u32 bytes) noexcept {
    using namespace op37_schema;
    Cursor c{static_cast<const char*>(frame), static_cast<const char*>(frame) + bytes};
    return take(c, "{\"op\":37,\"d\":{\"subscriptions\":") &&
           list(c, '{', '}', true, [](Cursor& g) noexcept { return snowflake(g) && take(g, ":") && entry(g); }) &&
           take(c, "}}") && c.at == c.end;
}
} // namespace maicord
