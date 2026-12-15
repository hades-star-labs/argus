// UTC times as the C# watcher keeps them: .NET's DateTime, to its 100 ns tick, written and read in the form
// System.Text.Json uses ("2026-11-30T06:59:34.6647905Z", the fraction's trailing zeros dropped), so the files and
// answers the C# service wrote and its clients read carry over unchanged.
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace hades::watcher::utc {

using Ticks = std::chrono::duration<int64_t, std::ratio<1, 10'000'000>>;
using Time = std::chrono::sys_time<Ticks>;

Time Now();

// Whole minutes and seconds as ticks, as TimeSpan.FromMinutes and FromSeconds give them.
constexpr Ticks Minutes(double minutes) { return Ticks((int64_t)(minutes * 600'000'000.0)); }
constexpr Ticks Seconds(double seconds) { return Ticks((int64_t)(seconds * 10'000'000.0)); }

// System.Text.Json's form of a UTC DateTime.
std::string Iso(Time time);
// Reads that form, or one with an offset in place of Z; nullopt for anything else.
std::optional<Time> ParseIso(const std::string &text);
// "HH:mm", for the log's times (the caller adds the Z).
std::string HourMinute(Time time);
// "HH:mm:ss".
std::string HourMinuteSecond(Time time);
// "ddd HH:mm" in the invariant culture, such as "Mon 09:30".
std::string DayHourMinute(Time time);
// Unix seconds and milliseconds, rounded down as DateTimeOffset.ToUnixTimeSeconds and Milliseconds do.
int64_t UnixSeconds(Time time);
int64_t UnixMilliseconds(Time time);
Time FromUnixMilliseconds(int64_t ms);
// DateTime.AddSeconds: the whole seconds, then the fraction's ticks rounded toward zero, as .NET 7 and later add them.
Time AddSeconds(Time time, double seconds);

}  // namespace hades::watcher::utc
