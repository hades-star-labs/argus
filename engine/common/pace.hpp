// The pauses of a person's length the jobs take before their orders (Program.HumanPause and BeforeOrder in
// watcher/MineJob.cs).
#pragma once

#include "utc.hpp"

namespace hades::watcher::pace {

struct Range {
    double Low, High;
};

// Looking over the star after it loads, before each order the jobs send, and watching after the work is done.
constexpr Range LookAround{1, 4};
constexpr Range BeforeOrder{0.5, 2.5};
constexpr Range StayAfter{5, 20};

// A time in the range, the mean of two uniform draws, so nearer the middle than the ends.
utc::Ticks HumanPause(Range range);

}  // namespace hades::watcher::pace
