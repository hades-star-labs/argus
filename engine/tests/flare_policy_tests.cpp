// The flare-up schedule's rules (service_state.cpp, policy::Flare*), as functions of the clock. New tests of the C++
// watcher, with no C# counterpart.
#include <doctest.h>

#include "service_state.hpp"

using namespace hades::watcher;
using namespace hades::watcher::service;
using utc::Minutes;

namespace {
const utc::Time Noon = utc::FromUnixMilliseconds(1797336000000LL);  // 2026-12-15 12:00Z
}

TEST_CASE("TheTimersAreReadAtOnceWhenNoneAreKnownOrTheFlareUpIsOver") {
    CHECK(*policy::FlarePeekDue(std::nullopt, std::nullopt, std::nullopt, Noon) == Noon);
    CHECK(*policy::FlarePeekDue(Noon - Minutes(2000), Noon - Minutes(10), Noon - Minutes(100), Noon) == Noon);
}

TEST_CASE("TheTimersAreReadMoreOftenAsTheStartNears") {
    auto due = [](double hoursAway) {
        return *policy::FlarePeekDue(Noon + Minutes(hoursAway * 60), Noon + Minutes(hoursAway * 60 + 1440), Noon, Noon);
    };
    CHECK(due(78) == Noon + Minutes(12 * 60));
    CHECK(due(20) == Noon + Minutes(180));
    CHECK(due(3) == Noon + Minutes(60));
    // Under way: the watch reads them.
    CHECK_FALSE(policy::FlarePeekDue(Noon - Minutes(60), Noon + Minutes(600), Noon - Minutes(90), Noon).has_value());
}

TEST_CASE("TheTimersGiveTheStartAndEnd") {
    // Between flare-ups: 78 h to the reveal, a day long.
    auto [start, end] = policy::FlareFromTimers(5620840, 0, Noon);
    CHECK(start == Noon + utc::Seconds(281042));
    CHECK(end == start + policy::FlareLength);
    // Under way: 10 h left.
    auto [start2, end2] = policy::FlareFromTimers(0, 10 * 3600 * 20, Noon);
    CHECK(end2 == Noon + Minutes(600));
    CHECK(start2 == end2 - policy::FlareLength);
}

TEST_CASE("TheRunUpLeavesTheHomeStarIdleThenTheWatchBegins") {
    utc::Time start = Noon + Minutes(180);
    utc::Time end = start + policy::FlareLength;
    CHECK_FALSE(policy::InFlarePrep(start, Noon));
    CHECK(policy::InFlarePrep(start, start - Minutes(119)));
    CHECK_FALSE(policy::InFlarePrep(start, start - Minutes(4)));
    CHECK_FALSE(policy::FlareWatchDue(start, end, start - Minutes(6)));
    CHECK(policy::FlareWatchDue(start, end, start - Minutes(5)));
    CHECK(policy::FlareWatchDue(start, end, end - Minutes(1)));
    CHECK_FALSE(policy::FlareWatchDue(start, end, end));
}

TEST_CASE("TheLastHomeVisitComesBeforeTheStart") {
    utc::Time start = Noon + Minutes(100);
    // An hourly visit due at 13:10 comes as it is; one due at 13:50 comes at 12:55, 45 min before the start.
    CHECK(policy::FlareNextVisit(Noon + Minutes(70), start, Noon) == Noon + Minutes(55));
    CHECK(policy::FlareNextVisit(Noon + Minutes(110), start, Noon) == Noon + Minutes(55));
    // Within 45 min of the start: no later than the watch.
    CHECK(policy::FlareNextVisit(Noon + Minutes(60), Noon + Minutes(30), Noon) == Noon + Minutes(25));
    // No flare-up known.
    CHECK(policy::FlareNextVisit(Noon + Minutes(60), std::nullopt, Noon) == Noon + Minutes(60));
}
