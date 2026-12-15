// The scan's room to steer (scan::ScanProgress::ReachAround, the dashboard's Scan steering panel): whether it can still
// finish on the planned counter and one either side, on a plan with rolls every hour after counter 100, counter 103
// planned (tooling/watcher-tests/ScanSteeringTests.cs).
#include <doctest.h>

#include "scan_plan.hpp"

#include <algorithm>

namespace scan = hades::watcher::scan;
namespace utc = hades::watcher::utc;
using Reach = std::vector<std::optional<int>>;
using scan::LeverOption;
using scan::ScanProgress;

namespace {

const utc::Time Noted = *utc::ParseIso("2026-11-18T10:00:00Z");

utc::Time Hours(double hours) { return Noted + utc::Seconds(hours * 3600); }

std::vector<utc::Time> Hourly() {
    std::vector<utc::Time> rolls;
    for (int hour = 1; hour <= 5; hour++) rolls.push_back(Hours(hour));
    return rolls;
}

// A crystal a minute saved, so the expected costs read plainly.
int PerMinute(int seconds) { return seconds / 60; }

struct Setup {
    int counterAtNote = 100, planned = 103;
    std::optional<utc::Ticks> scanTime;
    std::optional<utc::Time> naturalFinish;
    std::optional<utc::Time> earliestStart;
    int credits = 100000, cost = 40000, crystals = 1000;
    std::vector<LeverOption> levers;
};

ScanProgress Progress(const Setup &setup) {
    ScanProgress progress;
    progress.NotedAt = Noted;
    progress.CounterAtNote = setup.counterAtNote;
    progress.PlannedCounter = setup.planned;
    progress.RollsAt = Hourly();
    progress.ScanTime = setup.scanTime;
    progress.NaturalFinish = setup.naturalFinish;
    progress.EarliestStart = setup.earliestStart;
    progress.Credits = setup.credits;
    progress.ScanCost = setup.cost;
    progress.Crystals = setup.crystals;
    progress.Levers = setup.levers;
    return progress;
}

Reach ReachAround(const Setup &setup, utc::Time now, const std::function<int(int)> &crystalsFor = PerMinute, int span = 1) {
    auto reach = Progress(setup).ReachAround(now, crystalsFor, span);
    REQUIRE(reach);
    return *reach;
}

Setup Before(int planned = 103) {
    Setup setup;
    setup.planned = planned;
    setup.scanTime = utc::Seconds(2 * 3600);
    return setup;
}

Setup Running() {
    Setup setup;
    setup.naturalFinish = Hours(3.5);
    return setup;
}

constexpr int ByBrake = ScanProgress::ByBrake, ByMiner = ScanProgress::ByMiner;
constexpr int NeedsCredits = ScanProgress::NeedsCredits, NotEnoughCrystals = ScanProgress::NotEnoughCrystals;
const std::optional<int> None = std::nullopt;

}  // namespace

TEST_CASE("BeforeTheStartEveryCounterNearTheFinishIsFree") {
    CHECK(ReachAround(Before(), Noted) == Reach{0, 0, 0});
}

TEST_CASE("OnceAStartNowFinishesTooLateOneBackCostsCrystals") {
    // At 11:30 a 2 hour scan finishes by itself at 13:30, inside counter 103's window but 30 min 10 s after counter
    // 102's closes at 12:59:50.
    CHECK(ReachAround(Before(), Hours(1.5)) == Reach{30, 0, 0});
}

TEST_CASE("ARunningScanReachesBackWithCrystalsButNeverForward") {
    // Running, it finishes by itself at 13:30, in counter 103's window; 102's closes 30 min 10 s before that.
    CHECK(ReachAround(Running(), Hours(1)) == Reach{30, 0, None});
}

// Three either side, as the dashboard shows: counter 100, held when the plan was noted, moves on at 10:59:50, so a 2
// hour scan started now lands on it only with a speed-up of an hour and 10 s; 106 lies past the plan's last roll.
TEST_CASE("ThreeEitherSideReachToThePlansEdges") {
    CHECK(ReachAround(Before(), Noted, PerMinute, 3) == Reach{60, 0, 0, 0, 0, 0, None});
}

// The free levers come before crystals: on the running scan above at 11:00, counter 102 by the brake (not 30 crystals)
// and 104 by the Miner (not out of reach), while the free counter 103 stays free, and a lever whose time has passed
// leaves 101 at its crystals.
TEST_CASE("AFreeLeverComesBeforeCrystals") {
    utc::Time now = Hours(1);
    std::vector<LeverOption> levers{
        {102, scan::LeverBrake, "keep the artifact on longer", now + utc::Minutes(60)},
        {103, scan::LeverBrake, "pick the artifact up sooner", now + utc::Minutes(60)},
        {104, scan::LeverMiner, "keep the Miner at work for 10 min", now + utc::Minutes(30)},
        {101, scan::LeverBrake, "keep the artifact on longer", now - utc::Minutes(1)},
    };
    Setup setup = Running();
    setup.levers = levers;
    auto reach = Progress(setup).ReachWithLevers(now, PerMinute, 2);
    REQUIRE(reach);
    CHECK(*reach == Reach{90, ByBrake, 0, ByMiner, None});
    ScanProgress shown;
    shown.PlannedCounter = 103;
    shown.Levers = levers;
    std::vector<int> offsets;
    for (const auto &item : shown.LeversAround(now, 1)) offsets.push_back(item.first);
    std::sort(offsets.begin(), offsets.end());
    CHECK(offsets == std::vector<int>{-1, 0, 1});
}

// The levers' ticker: the most each can still move the counter, past the span too, from the options still to be done;
// none until the room is worked out.
TEST_CASE("TheLeverRoomCountsWhatEachCanStillDo") {
    utc::Time now = Hours(1);
    std::vector<LeverOption> levers{
        {102, scan::LeverBrake, "keep the artifact on longer", now + utc::Minutes(60)},
        {101, scan::LeverBrake, "keep the artifact on longer", now - utc::Minutes(1)},
        {105, scan::LeverBrake, "pick the artifact up sooner", now + utc::Minutes(60)},
        {104, scan::LeverMiner, "keep the Miner at work for 10 min", now + utc::Minutes(30)},
        {120, scan::LeverMiner, "keep the Miner at work to the finish", now + utc::Minutes(30)},
    };
    auto room = [&](const std::vector<LeverOption> &options, std::optional<utc::Time> leversAt) {
        ScanProgress progress;
        progress.PlannedCounter = 103;
        progress.Levers = options;
        progress.LeversAt = leversAt;
        return progress.LeverRoom(now);
    };
    auto some = room(levers, now);
    REQUIRE(some);
    CHECK(std::make_tuple(some->BrakeBack, some->BrakeForward, some->MinerForward) == std::make_tuple(1, 2, 17));
    auto none = room({}, now);
    REQUIRE(none);
    CHECK(std::make_tuple(none->BrakeBack, none->BrakeForward, none->MinerForward) == std::make_tuple(0, 0, 0));
    CHECK(!room(levers, std::nullopt));
}

// The counters table: each counter comes with the roll that brings it and goes with the next; the one held when the
// plan was noted came by then, and the plan cannot say when the last it places goes.
TEST_CASE("EachCounterComesWithItsRollAndGoesWithTheNext") {
    Setup setup;
    setup.counterAtNote = 101;
    auto rows = Progress(setup).Windows(3);
    std::vector<int> counters;
    for (const auto &row : rows) counters.push_back(row.Counter);
    CHECK(counters == std::vector<int>{101, 102, 103, 104, 105, 106});
    auto same = [](const ScanProgress::Window &row, int offset, int counter, utc::Time reached,
                   std::optional<utc::Time> until) {
        return row.Offset == offset && row.Counter == counter && row.Reached == reached && row.Until == until;
    };
    CHECK(same(rows[0], -2, 101, Noted, Hours(1)));
    CHECK(same(rows[2], 0, 103, Hours(2), Hours(3)));
    CHECK(same(rows[5], 3, 106, Hours(5), std::nullopt));
}

// Before its scanner is ready nothing starts: with the scanner done at 11:30, a 2 hour scan finishes by itself at 13:30
// at the soonest, in counter 103's window, and counter 102's closes 30 min 10 s before that.
TEST_CASE("NothingStartsBeforeTheScannerIsReady") {
    Setup setup = Before();
    setup.earliestStart = Hours(1.5);
    CHECK(ReachAround(setup, Noted) == Reach{30, 0, 0});
}

// Only what can be paid for counts: before the start, a store short of the scan's cost makes every finish still in
// reach need credits; a speed-up dearer than the crystals in store is not enough crystals; a running scan needs no
// credits.
TEST_CASE("AFinishCountsOnlyWhenItCanBePaidFor") {
    Setup poor = Before();
    poor.credits = 31520;
    CHECK(ReachAround(poor, Hours(1.5)) == Reach{NeedsCredits, NeedsCredits, NeedsCredits});
    Setup fewCrystals = Before();
    fewCrystals.crystals = 20;
    CHECK(ReachAround(fewCrystals, Hours(1.5)) == Reach{NotEnoughCrystals, 0, 0});
    Setup running = Running();
    running.credits = 0;
    CHECK(ReachAround(running, Hours(1)) == Reach{30, 0, None});
}

TEST_CASE("AWindowThatHasPassedOrCostsOverTheCapIsOutOfReach") {
    CHECK(ReachAround(Before(101), Hours(3)) == Reach{None, None, None});
    auto dear = ReachAround(Before(), Hours(2.5), [](int) { return 500; });
    CHECK(!dear.at(0));
}
