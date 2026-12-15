#include "utc.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>

namespace hades::watcher::utc {

namespace {

using std::chrono::floor;

// Floors toward the past, as .NET does for times before 1970 too.
int64_t FloorDiv(int64_t value, int64_t by) { return value / by - (value % by != 0 && (value < 0) != (by < 0)); }

bool Digits(const std::string &text, size_t at, size_t count, int &value) {
    if (at + count > text.size()) return false;
    value = 0;
    for (size_t i = at; i < at + count; i++) {
        if (!std::isdigit((unsigned char)text[i])) return false;
        value = value * 10 + (text[i] - '0');
    }
    return true;
}

}  // namespace

Time Now() { return std::chrono::time_point_cast<Ticks>(std::chrono::system_clock::now()); }

std::string Iso(Time time) {
    auto day = floor<std::chrono::days>(time);
    std::chrono::year_month_day date{day};
    std::chrono::hh_mm_ss<Ticks> clock{time - day};
    char text[48];
    std::snprintf(text, sizeof text, "%04d-%02u-%02uT%02d:%02d:%02d", (int)date.year(), (unsigned)date.month(),
                  (unsigned)date.day(), (int)clock.hours().count(), (int)clock.minutes().count(),
                  (int)clock.seconds().count());
    std::string result = text;
    int64_t fraction = clock.subseconds().count();
    if (fraction != 0) {
        char digits[16];
        std::snprintf(digits, sizeof digits, "%07lld", (long long)fraction);
        std::string kept = digits;
        kept.erase(kept.find_last_not_of('0') + 1);
        result += "." + kept;
    }
    return result + "Z";
}

std::optional<Time> ParseIso(const std::string &text) {
    int year, month, day, hour, minute, second;
    if (!Digits(text, 0, 4, year) || text.size() < 19 || text[4] != '-' || !Digits(text, 5, 2, month) ||
        text[7] != '-' || !Digits(text, 8, 2, day) || text[10] != 'T' || !Digits(text, 11, 2, hour) ||
        text[13] != ':' || !Digits(text, 14, 2, minute) || text[16] != ':' || !Digits(text, 17, 2, second)) {
        return std::nullopt;
    }
    size_t at = 19;
    int64_t fraction = 0;
    if (at < text.size() && text[at] == '.') {
        size_t start = ++at;
        while (at < text.size() && std::isdigit((unsigned char)text[at])) at++;
        size_t count = at - start;
        if (count == 0 || count > 7) return std::nullopt;
        for (size_t i = start; i < start + 7; i++) fraction = fraction * 10 + (i < at ? text[i] - '0' : 0);
    }
    int offsetMinutes = 0;
    if (at < text.size() && text[at] == 'Z') {
        at++;
    } else if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
        int offsetHours, offsetMins;
        if (!Digits(text, at + 1, 2, offsetHours) || at + 3 >= text.size() || text[at + 3] != ':' ||
            !Digits(text, at + 4, 2, offsetMins)) {
            return std::nullopt;
        }
        offsetMinutes = (offsetHours * 60 + offsetMins) * (text[at] == '-' ? -1 : 1);
        at += 6;
    }
    if (at != text.size()) return std::nullopt;
    std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month((unsigned)month),
                                     std::chrono::day((unsigned)day)};
    if (!date.ok() || hour > 23 || minute > 59 || second > 59) return std::nullopt;
    Time time = std::chrono::sys_days(date) + std::chrono::hours(hour) + std::chrono::minutes(minute) +
                std::chrono::seconds(second) + Ticks(fraction) - std::chrono::minutes(offsetMinutes);
    return time;
}

std::string HourMinute(Time time) {
    std::chrono::hh_mm_ss<Ticks> clock{time - floor<std::chrono::days>(time)};
    char text[8];
    std::snprintf(text, sizeof text, "%02d:%02d", (int)clock.hours().count(), (int)clock.minutes().count());
    return text;
}

std::string HourMinuteSecond(Time time) {
    std::chrono::hh_mm_ss<Ticks> clock{time - floor<std::chrono::days>(time)};
    char text[12];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", (int)clock.hours().count(), (int)clock.minutes().count(),
                  (int)clock.seconds().count());
    return text;
}

std::string DayHourMinute(Time time) {
    static const char *const Days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    std::chrono::weekday day{floor<std::chrono::days>(time)};
    return std::string(Days[day.c_encoding()]) + " " + HourMinute(time);
}

int64_t UnixSeconds(Time time) { return FloorDiv(time.time_since_epoch().count(), 10'000'000); }
int64_t UnixMilliseconds(Time time) { return FloorDiv(time.time_since_epoch().count(), 10'000); }
Time FromUnixMilliseconds(int64_t ms) { return Time(Ticks(ms * 10'000)); }

Time AddSeconds(Time time, double seconds) {
    double whole = std::trunc(seconds);
    int64_t ticks = (int64_t)whole * 10'000'000 + (int64_t)((seconds - whole) * 10'000'000.0);
    return time + Ticks(ticks);
}

}  // namespace hades::watcher::utc
