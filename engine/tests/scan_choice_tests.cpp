// How the scan job chooses among the finishes a plan reaches (scan::ChooseScan), and how a plan tracks the counter
// (ScanPlan::ExpectedCounter). No game state: the options are made up.
#include <doctest.h>

#include "scan_plan.hpp"

// Make's options name only the fields a test sets, as the C# named arguments do; the rest keep their defaults.
#pragma clang diagnostic ignored "-Wmissing-designated-field-initializers"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"

using namespace hades::pilot;
using Option = scan::ScanOption;

namespace {

struct Made {
    std::string result = "SL1_2, no planet";
    bool wanted = true;
    std::optional<double> distance;
    int crystals = 0;
    bool leftAlone = true;
    int finish = 1000;
};

Option Make(int rolls, Made made = {}) {
    return Option{rolls,         made.leftAlone ? made.finish - 100 : 0,
                  made.finish,   made.leftAlone,
                  made.crystals, made.result,
                  made.wanted,   made.distance,
                  std::nullopt};
}

std::optional<int> Choose(const std::vector<Option> &options, const std::optional<std::string> &want, bool strict,
                          std::optional<int> wantRolls, std::optional<double> keepDistance = std::nullopt,
                          const std::optional<std::string> &keepResult = std::nullopt) {
    auto chosen = scan::ChooseScan(options, want, strict, wantRolls, keepDistance, keepResult);
    return chosen ? std::optional<int>(chosen->Rolls) : std::nullopt;
}

const std::string Gas = "gas_lv1";

}  // namespace

TEST_CASE("NoOptionsChoosesNothing") { CHECK(!Choose({}, std::nullopt, true, std::nullopt)); }

TEST_CASE("WantedPlanetBeatsANearerSectorWithoutIt") {
    Option near = Make(1, {.wanted = false, .distance = 10});
    Option far = Make(2, {.result = "SL1_0, gas_lv1", .wanted = true, .distance = 5000});
    CHECK(Choose({near, far}, Gas, true, std::nullopt) == 2);
}

TEST_CASE("StrictChoosesNothingWhenNoOptionHoldsTheWantedPlanet") {
    std::vector<Option> options{Make(0, {.wanted = false, .distance = 100}),
                                Make(1, {.wanted = false, .distance = 50})};
    CHECK(!Choose(options, Gas, true, std::nullopt));
}

TEST_CASE("NotStrictFallsBackToTheNearestWhenNoOptionHoldsTheWantedPlanet") {
    std::vector<Option> options{Make(0, {.wanted = false, .distance = 100}),
                                Make(1, {.wanted = false, .distance = 50})};
    CHECK(Choose(options, Gas, false, std::nullopt) == 1);
}

// Scan 8 (19 November 2026): a started --counter scan whose kept result was lost to a restart, and then kept the wrong
// one, still takes the finish on its counter, 57 crystals where another empty sector costs 21.
TEST_CASE("AStartedScanKeepsToItsCounterAfterLosingItsKeptResult") {
    Option onCounter = Make(90, {.result = "SL1_1, no planet; Cerberus base 124",
                                 .distance = 124,
                                 .crystals = 57,
                                 .leftAlone = false,
                                 .finish = 900});
    Option cheaper = Make(97, {.result = "SL1_1, no planet; Cerberus base 948",
                               .distance = 948,
                               .crystals = 21,
                               .leftAlone = false,
                               .finish = 1000});
    Option byItself =
        Make(100, {.result = "SL1_1, no planet; Cerberus base 2465", .distance = 2465, .crystals = 0, .finish = 1100});
    std::vector<Option> options{onCounter, cheaper, byItself};
    CHECK(Choose(options, std::nullopt, false, 90) == 90);
    CHECK(Choose(options, std::nullopt, false, 90, 948, cheaper.Result) == 90);
    CHECK(Choose(options, std::nullopt, false, std::nullopt, 948, cheaper.Result) == 97);
}

TEST_CASE("NearestToTheAimWins") {
    std::vector<Option> options{Make(0, {.distance = 900}), Make(1, {.distance = 300}), Make(2, {.distance = 600})};
    CHECK(Choose(options, std::nullopt, true, std::nullopt) == 1);
}

TEST_CASE("WithinTheToleranceFewerCrystalsWin") {
    double tolerance = scan::DistanceTolerance;
    Option nearerButPaid = Make(0, {.distance = 100, .crystals = 5, .leftAlone = false});
    Option freeAndLevel = Make(1, {.distance = 100 + tolerance, .crystals = 0});
    CHECK(Choose({nearerButPaid, freeAndLevel}, std::nullopt, true, std::nullopt) == 1);
}

TEST_CASE("BeyondTheToleranceTheNearerWinsEvenIfPaid") {
    double tolerance = scan::DistanceTolerance;
    Option nearerButPaid = Make(0, {.distance = 100, .crystals = 5, .leftAlone = false});
    Option freeButFar = Make(1, {.distance = 100 + tolerance + 1, .crystals = 0});
    CHECK(Choose({nearerButPaid, freeButFar}, std::nullopt, true, std::nullopt) == 0);
}

TEST_CASE("OnEqualCrystalsLeftAloneWinsThenTheEarliestFinish") {
    Option spedUp = Make(0, {.distance = 100, .crystals = 0, .leftAlone = false, .finish = 500});
    Option alone = Make(1, {.distance = 100, .crystals = 0, .leftAlone = true, .finish = 900});
    Option aloneLater = Make(2, {.distance = 100, .crystals = 0, .leftAlone = true, .finish = 1200});
    CHECK(Choose({aloneLater, spedUp, alone}, std::nullopt, true, std::nullopt) == 1);
}

TEST_CASE("WithoutAnAimTheEarliestFreeFinishWins") {
    std::vector<Option> options{Make(3, {.finish = 3000}), Make(1, {.finish = 1000}), Make(2, {.finish = 2000})};
    CHECK(Choose(options, std::nullopt, true, std::nullopt) == 1);
}

TEST_CASE("AskedCounterTakesOnlyThatFinishEvenWhenAnotherIsNearer") {
    std::vector<Option> options{Make(2, {.distance = 50}), Make(9, {.distance = 400}), Make(14, {.distance = 10})};
    CHECK(Choose(options, std::nullopt, true, 9) == 9);
}

TEST_CASE("AskedCounterOutOfReachChoosesNothingWhileStrict") {
    CHECK(!Choose({Make(2), Make(3)}, std::nullopt, true, 9));
}

TEST_CASE("AskedCounterOutOfReachFallsBackOnceTheScanHasStarted") {
    std::vector<Option> options{Make(2, {.distance = 90}), Make(3, {.distance = 30})};
    CHECK(Choose(options, std::nullopt, false, 9) == 3);
}

// A started scan keeps its plan for the fewest crystals: never spends to do better than the planned distance.
TEST_CASE("StartedScanDoesNotPayForANearerResultThanPlanned") {
    Option planned = Make(5, {.distance = 400, .crystals = 0, .leftAlone = true, .finish = 3000});
    Option nearer = Make(4, {.distance = 20, .crystals = 60, .leftAlone = false, .finish = 2000});
    CHECK(Choose({nearer, planned}, std::nullopt, false, std::nullopt, 400) == 5);
}

// Nothing changed: a free last-minute speed-up a little nearer the aim does not replace the finish it was started for.
TEST_CASE("StartedScanKeepsTheFinishItWasStartedForWhenThePlanHolds") {
    Option planned = Make(5, {.result = "SL1_0, gas_lv1; gas_lv1 400 at 10 degrees",
                              .distance = 400,
                              .crystals = 0,
                              .leftAlone = true,
                              .finish = 3000});
    Option freeNearer = Make(4, {.result = "SL1_0, gas_lv1; gas_lv1 395 at 80 degrees",
                                 .distance = 395,
                                 .crystals = 0,
                                 .leftAlone = false,
                                 .finish = 2990});
    CHECK(Choose({freeNearer, planned}, std::nullopt, false, std::nullopt, 400, planned.Result) == 5);
}

// An extra roll moved the chosen location earlier: it pays to reach it rather than swap to a free one as near the aim.
TEST_CASE("RescueGoesForTheChosenLocationBeforeAFreeOneAsNear") {
    Option chosen = Make(5, {.result = "SL1_0, gas_lv1; gas_lv1 400 at 10 degrees",
                             .distance = 400,
                             .crystals = 30,
                             .leftAlone = false,
                             .finish = 2000});
    Option freeAsNear = Make(6, {.result = "SL1_0, gas_lv1; gas_lv1 395 at 170 degrees",
                                 .distance = 395,
                                 .crystals = 0,
                                 .leftAlone = true,
                                 .finish = 3000});
    CHECK(Choose({freeAsNear, chosen}, std::nullopt, false, std::nullopt, 400, chosen.Result) == 5);
}

// Scan 7's case of one extra roll: the finish lands on counter 926, also empty, so the scan is left alone rather than
// sped up for 8 crystals to reach counter 925's asteroid fields.
TEST_CASE("RescueForAnEmptySectorTakesAnyEmptyResultAtTheLowestPrice") {
    Option planned = Make(74, {.result = "SL1_2, no planet; first asteroid 2315 at -10 degrees",
                               .crystals = 8,
                               .leftAlone = false,
                               .finish = 2000});
    Option freeEmpty = Make(75, {.result = "SL1_2, no planet; first asteroid 1567 at -166 degrees",
                                 .crystals = 0,
                                 .leftAlone = true,
                                 .finish = 3000});
    Option paidBase = Make(73, {.result = "SL1_1, no planet, 1 Cerberus base",
                                .wanted = false,
                                .crystals = 11,
                                .leftAlone = false,
                                .finish = 1500});
    CHECK(Choose({paidBase, planned, freeEmpty}, std::string("empty"), false, std::nullopt, std::nullopt,
                 planned.Result) == 75);
}

TEST_CASE("RescueSwapsOnlyWhenTheChosenLocationIsOutOfReach") {
    Option freeAsNear = Make(6, {.result = "SL1_0, gas_lv1; gas_lv1 395 at 170 degrees",
                                 .distance = 395,
                                 .crystals = 0,
                                 .leftAlone = true,
                                 .finish = 3000});
    Option nearer = Make(5, {.result = "SL1_0, gas_lv1; gas_lv1 100 at 20 degrees",
                             .distance = 100,
                             .crystals = 40,
                             .leftAlone = false,
                             .finish = 2000});
    CHECK(Choose({nearer, freeAsNear}, std::nullopt, false, std::nullopt, 400,
                 std::string("SL1_0, gas_lv1; gas_lv1 400 at 10 degrees")) == 6);
}

// Walking back in time from the scan's own finish: of two finishes at the same price, the later comes first.
TEST_CASE("RescueAtTheSamePriceTakesTheLaterFinish") {
    std::vector<Option> options{
        Make(6, {.result = "SL1_1, no planet, 1 Cerberus base",
                 .wanted = false,
                 .crystals = 0,
                 .leftAlone = true,
                 .finish = 3000}),
        Make(4, {.wanted = true, .crystals = 1, .leftAlone = false, .finish = 2500}),
        Make(5, {.wanted = true, .crystals = 1, .leftAlone = false, .finish = 2800}),
    };
    CHECK(Choose(options, std::string(scan::EmptySector), false, std::nullopt) == 5);
}

// A roll changed the free finish: of the finishes as good as planned, the cheapest, not the nearest.
TEST_CASE("RescueTakesTheCheapestFinishAsGoodAsPlanned") {
    std::vector<Option> options{
        Make(6, {.distance = 2500, .crystals = 0, .leftAlone = true, .finish = 3000}),
        Make(5, {.distance = 405, .crystals = 4, .leftAlone = false, .finish = 2900}),
        Make(4, {.distance = 380, .crystals = 40, .leftAlone = false, .finish = 2000}),
        Make(3, {.distance = 900, .crystals = 1, .leftAlone = false, .finish = 2950}),
    };
    CHECK(Choose(options, std::nullopt, false, std::nullopt, 400) == 5);
}

TEST_CASE("RescueNeedsTheWantedTypeBeforeCrystals") {
    std::vector<Option> options{
        Make(6, {.result = "SL1_1, no planet, 1 Cerberus base",
                 .wanted = false,
                 .crystals = 0,
                 .leftAlone = true,
                 .finish = 3000}),
        Make(5, {.wanted = true, .crystals = 7, .leftAlone = false, .finish = 2900}),
        Make(4, {.wanted = true, .crystals = 3, .leftAlone = false, .finish = 2500}),
    };
    CHECK(Choose(options, std::string(scan::EmptySector), false, std::nullopt) == 4);
}

// No finish within reach comes near the planned aim: no crystals for a nearer miss.
TEST_CASE("RescueWithNothingAsGoodAsPlannedTakesTheCheapestOfTheWantedType") {
    std::vector<Option> options{Make(6, {.distance = 2500, .crystals = 0}),
                                Make(5, {.distance = 900, .crystals = 30, .leftAlone = false})};
    CHECK(Choose(options, std::nullopt, false, std::nullopt, 400) == 6);
}

// The distance cannot be kept, and the free finish has the wrong type: it still pays, the least, for the wanted type.
TEST_CASE("RescueOffTheAimStillPaysTheLeastForTheWantedType") {
    std::vector<Option> options{
        Make(6, {.result = "SL1_1, no planet, 1 Cerberus base",
                 .wanted = false,
                 .distance = 300,
                 .crystals = 0,
                 .leftAlone = true,
                 .finish = 3000}),
        Make(5, {.wanted = true, .distance = 2000, .crystals = 20, .leftAlone = false, .finish = 2800}),
        Make(4, {.wanted = true, .distance = 900, .crystals = 90, .leftAlone = false, .finish = 1500}),
    };
    CHECK(Choose(options, Gas, false, std::nullopt, 400) == 5);
}

TEST_CASE("StartedScanBreaksATieInCrystalsByTheAim") {
    std::vector<Option> options{Make(6, {.distance = 2500, .crystals = 0, .finish = 3000}),
                                Make(5, {.distance = 900, .crystals = 0, .leftAlone = false, .finish = 2990})};
    CHECK(Choose(options, std::nullopt, false, std::nullopt) == 5);
}

TEST_CASE("AskedCounterWithoutTheWantedPlanetChoosesNothingWhileStrict") {
    std::vector<Option> options{Make(9, {.wanted = false}), Make(10, {.result = "SL1_0, gas_lv1", .wanted = true})};
    CHECK(!Choose(options, Gas, true, 9));
}

TEST_CASE("ExpectedCounterCountsTheRollsUpToTheTick") {
    scan::ScanPlan plan;
    plan.RollTicks = {100, 250, 250, 900};
    plan.Counter = 1000;
    plan.Tick = 50;
    CHECK(plan.ExpectedCounter(50) == 1000);
    CHECK(plan.ExpectedCounter(149) == 1000);
    CHECK(plan.ExpectedCounter(150) == 1001);
    CHECK(plan.ExpectedCounter(300) == 1003);
    CHECK(plan.ExpectedCounter(5000) == 1004);
}
