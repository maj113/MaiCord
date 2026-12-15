#include "maicord/ui/text/timestamp_format.hpp"

#include "maicord/core/decimal.hpp"
#include "maicord/core/name_list.hpp"

#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_system_time.hpp"
#include "maicord/os/date_format.hpp"
#include "maicord/os/local_time.hpp"
#include "maicord/os/text.hpp"

namespace maicord {
namespace {

inline constexpr u64 kWindowsToUnixSeconds = 11'644'473'600ull;
HourCycle g_hour_cycle = HourCycle::automatic;
u32 g_format_revision;
inline constexpr u64 kFileTimeTicksPerSecond = 10'000'000ull;

bool append_ascii(Slice<char> output, u32* used, const char* value, u32 bytes) noexcept {
    if (bytes > output.count - *used) return false;
    for (u32 index = 0; index < bytes; ++index) output[*used + index] = value[index];
    *used += bytes;
    return true;
}

bool append_u64(Slice<char> output, u32* used, u64 value) noexcept {
    if (decimal_digits(value) > output.count - *used) return false;
    *used += decimal_write(output.data + *used, value);
    return true;
}

bool append_wide_utf8(Slice<char> output, u32* used, const wchar_t* value, u32 units) noexcept {
    // Times and dates are mostly ASCII, and the narrowing is then exact.
    u32 ascii = 0;
    while (ascii < units && value[ascii] < 0x80) ++ascii;
    if (ascii == units) {
        if (units == 0 || units > output.count - *used) return false;
        for (u32 index = 0; index < units; ++index) output[*used + index] = static_cast<char>(value[index]);
        *used += units;
        return true;
    }
    // A lone surrogate fails the whole text. Without room Windows would report the size it needs instead.
    const u32 bytes = output.count > *used ? utf16_to_utf8(value, units, output.data + *used, output.count - *used, true) : 0;
    *used += bytes;
    return bytes != 0;
}

bool unix_seconds_convertible(u64 seconds) noexcept {
    return seconds <= ~0ull - kWindowsToUnixSeconds &&
           seconds + kWindowsToUnixSeconds <= ~0ull / kFileTimeTicksPerSecond;
}

bool unix_to_local(u64 seconds, CalendarTime* local) noexcept {
    return unix_seconds_convertible(seconds) && local_time_from_unix(static_cast<i64>(seconds), local);
}

bool append_date(Slice<char> output, u32* used, const CalendarTime& time, u32 flags) noexcept {
    wchar_t formatted[96]{};
    const int units = format_date(LOCALE_NAME_USER_DEFAULT, flags, &time, nullptr, formatted,
                                  static_cast<int>(sizeof(formatted) / sizeof(formatted[0])));
    return units > 1 && append_wide_utf8(output, used, formatted, static_cast<u32>(units - 1));
}

bool append_time(Slice<char> output, u32* used, const CalendarTime& time, bool seconds) noexcept {
    wchar_t formatted[64]{};
    const u32 flags = seconds ? 0 : TIME_NOSECONDS;
    // An explicit picture keeps the locale's AM/PM designators and digits.
    const wchar_t* picture = g_hour_cycle == HourCycle::h12   ? (seconds ? L"h:mm:ss tt" : L"h:mm tt")
                             : g_hour_cycle == HourCycle::h23 ? (seconds ? L"HH:mm:ss" : L"HH:mm")
                                                                     : nullptr;
    int units = format_time(LOCALE_NAME_USER_DEFAULT, picture ? 0 : flags, &time, picture, formatted,
                            static_cast<int>(sizeof(formatted) / sizeof(formatted[0])));
    while (picture && units > 1 && formatted[units - 2] == L' ')
        --units; // locales without AM/PM designators
    return units > 1 && append_wide_utf8(output, used, formatted, static_cast<u32>(units - 1));
}

TimestampFormatResult format_relative(i64 timestamp, u64 now, Slice<char> output) noexcept {
    // Unsigned arithmetic: before 1970 the difference is now plus the time's distance from 1970.
    const bool future = timestamp > 0 && static_cast<u64>(timestamp) > now;
    const u64 difference = future ? static_cast<u64>(timestamp) - now : now - static_cast<u64>(timestamp);
    // The units from the largest: seconds in a unit and how often to refresh, and their names in the same order.
    static constexpr struct {
        u64 seconds, refresh;
    } units[] = {{31'536'000, 86'400}, {2'592'000, 86'400}, {604'800, 3'600}, {86'400, 3'600},
                 {3'600, 60},          {60, 1},             {1, 1}};
    NameList name{"year\0month\0week\0day\0hour\0minute\0second\0"};
    const auto* unit = units;
    while (unit->seconds > 1 && difference < unit->seconds) {
        ++unit;
        name.next();
    }
    const u64 amount = maximum<u64>(1, difference / unit->seconds);
    u32 used = 0;
    const bool written = (!future || append_ascii(output, &used, "in ", 3)) &&
                         append_u64(output, &used, amount) && append_ascii(output, &used, " ", 1) &&
                         append_ascii(output, &used, name.at, name.bytes) &&
                         (amount == 1 || append_ascii(output, &used, "s", 1)) &&
                         (future || append_ascii(output, &used, " ago", 4));
    return TimestampFormatResult{written && now <= ~0ull - unit->refresh ? now + unit->refresh : 0,
                                 written ? used : 0, written};
}

} // namespace

bool timestamp_set_hour_cycle(HourCycle cycle) noexcept {
    if (static_cast<u8>(cycle) > static_cast<u8>(HourCycle::h23) || cycle == g_hour_cycle) return false;
    g_hour_cycle = cycle;
    ++g_format_revision;
    return true;
}
HourCycle timestamp_hour_cycle() noexcept { return g_hour_cycle; }
u32 timestamp_format_revision() noexcept { return g_format_revision; }
void timestamp_format_settings_changed() noexcept { ++g_format_revision; }

namespace {
// A date in the fixed en-US picture, in local time.
TimestampFormatResult format_en_us_date(u64 seconds, Slice<char> output, const wchar_t* picture) noexcept {
    CalendarTime time{};
    wchar_t text[96]{};
    u32 used = 0;
    if (!unix_to_local(seconds, &time)) return {};
    const int count = format_date(L"en-US", 0, &time, picture, text, 96);
    const bool valid = count > 1 && append_wide_utf8(output, &used, text, static_cast<u32>(count - 1));
    return {0, valid ? used : 0, valid};
}
} // namespace
TimestampFormatResult format_profile_date(u64 seconds, Slice<char> output) noexcept {
    return format_en_us_date(seconds, output, L"MMM d, yyyy");
}
#if defined(MAICORD_TOUCH_SHELL)
TimestampFormatResult format_long_date(u64 seconds, Slice<char> output) noexcept {
    return format_en_us_date(seconds, output, L"MMMM d, yyyy");
}
#endif

TimestampFormatResult format_timestamp_calendar(u64 unix_seconds, u64 now_unix_seconds,
                                                Slice<char> output) noexcept {
    CalendarTime local{}, now{}, neighbour{};
    if (!output.data || output.count == 0 || !unix_to_local(unix_seconds, &local) ||
        !unix_to_local(now_unix_seconds, &now) || !unix_seconds_convertible(now_unix_seconds + 86'400))
        return TimestampFormatResult{};
    const auto same_day = [](const CalendarTime& a, const CalendarTime& b) noexcept {
        return a.wYear == b.wYear && a.wMonth == b.wMonth && a.wDay == b.wDay;
    };
    u32 used = 0;
    bool written = false;
    // The label changes at the next local midnight; refresh hourly so a
    // retained "Today at" header rolls over to "Yesterday at" in time. Past
    // dates never change.
    u64 refresh = 3'600;
    // The neighbouring days convert only when the day differs from today.
    const auto day_is = [&](u64 seconds) noexcept {
        return unix_to_local(seconds, &neighbour) && same_day(local, neighbour);
    };
    if (same_day(local, now)) {
        written = append_ascii(output, &used, "Today at ", 9) && append_time(output, &used, local, false);
    } else if (day_is(now_unix_seconds >= 86'400 ? now_unix_seconds - 86'400 : 0)) {
        written = append_ascii(output, &used, "Yesterday at ", 13) && append_time(output, &used, local, false);
    } else if (day_is(now_unix_seconds + 86'400)) {
        // Only tomorrow shows a time; later days show the date alone.
        written = append_ascii(output, &used, "Tomorrow at ", 12) && append_time(output, &used, local, false);
    } else if (unix_seconds > now_unix_seconds) {
        written = append_date(output, &used, local, DATE_SHORTDATE);
    } else {
        written = append_date(output, &used, local, DATE_SHORTDATE) && append_ascii(output, &used, " ", 1) &&
                  append_time(output, &used, local, false);
        refresh = 0;
    }
    return TimestampFormatResult{written && refresh && now_unix_seconds <= ~0ull - refresh
                                     ? now_unix_seconds + refresh
                                     : 0,
                                 written ? used : 0, written};
}

TimestampFormatResult format_timestamp_local(i64 unix_seconds, char style,
                                                            u64 now_unix_seconds,
                                                            Slice<char> output) noexcept {
    if (!output.data || output.count == 0) return TimestampFormatResult{};
    if (style == 'R') return format_relative(unix_seconds, now_unix_seconds, output);
    // local_time_from_unix refuses a time it cannot convert.
    CalendarTime local{};
    if (!local_time_from_unix(unix_seconds, &local)) return TimestampFormatResult{};
    u32 used = 0;
    bool written = false;
    switch (style) {
    case 't':
    case 'T':
        written = append_time(output, &used, local, style == 'T');
        break;
    case 'd':
        written = append_date(output, &used, local, DATE_SHORTDATE);
        break;
    case 'D':
        written = append_date(output, &used, local, DATE_LONGDATE);
        break;
    case 'S':
    case 's':
        written = append_date(output, &used, local, DATE_SHORTDATE) &&
                  append_ascii(output, &used, " ", 1) && append_time(output, &used, local, style == 'S');
        break;
    default: // 'F' and 'f'
        written = append_date(output, &used, local, DATE_LONGDATE) && append_ascii(output, &used, " ", 1) &&
                  append_time(output, &used, local, false);
        break;
    }
    return TimestampFormatResult{0, written ? used : 0, written};
}

TimestampClockShape timestamp_clock_shape() noexcept {
    // The client picks a fixed timestamp column from the formatted time of
    // day: a trailing AM/PM, a short 24-hour time, or anything longer.
    constexpr u64 kSample = 1'700'000'000ull;
    char storage[kMessageMarkdownTimestampMaximumBytes]{};
    const auto formatted = format_timestamp_local(kSample, 't', kSample, Slice<char>{storage, sizeof(storage)});
    if (!formatted.ok || formatted.bytes < 2) return TimestampClockShape::meridiem;
    const char* end = storage + formatted.bytes;
    if ((end[-1] == 'M' || end[-1] == 'm') && (end[-2] == 'A' || end[-2] == 'P' || end[-2] == 'a' || end[-2] == 'p'))
        return TimestampClockShape::meridiem;
    u32 characters = 0;
    for (u32 i = 0; i < formatted.bytes; ++i) characters += (static_cast<u8>(storage[i]) & 0xC0u) != 0x80u;
    return characters <= 5 ? TimestampClockShape::short_time : TimestampClockShape::wide;
}

} // namespace maicord
