// The scan job's surprise hold (scan::RollFreeze) as the Miner steering (scan::SteerMiner) runs through it, for a scan
// with --mining yes steering to a counter: a surprise stops the Miner and holds it stopped for the grace period, the
// only lever that adds rolls; a plan that suddenly needs the Miner the last plan had stopped is itself a surprise
// (tooling/watcher-tests/RollFreezeTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "mining.hpp"
#include "scan_plan.hpp"

#include <filesystem>
#include <random>

using namespace hades;
namespace scan = hades::watcher::scan;
namespace mining = hades::watcher::mining;
namespace utc = hades::watcher::utc;

namespace {

mining::MiningDuty Miner(bool more) {
    auto folder = std::filesystem::temp_directory_path() / ("mining-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    mining::MiningDuty duty([](game::Object *) { return true; }, folder.string());
    duty.SetMore(more);
    return duty;
}

// TestRollFreeze.Steer: a scan asked for with --mining yes, steering to counter 481765119.
std::optional<bool> Steer(scan::RollFreeze &freeze, bool planNeedsMiner, std::optional<bool> lastChoice,
                          mining::MiningDuty &miner) {
    scan::ScanPlan plan;
    plan.Mining = planNeedsMiner;
    return scan::SteerMiner(true, plan, &miner, lastChoice, 481765119, freeze);
}

}  // namespace

// The 19 November 2026 case: an artifact dropped on a planet and the plan made at once wanting the Miner, with the
// artifact taken back 35 s later. The Miner stays stopped through the hold, and only the plan made after it decides.
TEST_CASE("APlanThatSuddenlyNeedsTheMinerHoldsItStoppedForTheGrace") {
    test::CapturedLog log;
    scan::RollFreeze freeze;
    auto miner = Miner(false);
    CHECK(Steer(freeze, false, std::nullopt, miner) == false);
    CHECK(!miner.More());

    CHECK(Steer(freeze, true, false, miner) == true);
    CHECK(!miner.More());
    REQUIRE(freeze.Until());
    utc::Time until = *freeze.Until();
    CHECK(freeze.Holds(until - utc::Seconds(1)));
    auto left = until - utc::Now();
    CHECK(left >= scan::RollFreeze::Grace - utc::Minutes(1));
    CHECK(left <= scan::RollFreeze::Grace);
    CHECK(log.Contains("surprise: the plan now needs the Miner the last plan had stopped"));
    CHECK(log.Contains("the Miner is needed, but the surprise hold keeps it stopped"));

    // A later plan that still needs it is no new surprise, and the hold keeps its end.
    CHECK(Steer(freeze, true, true, miner) == true);
    CHECK(!miner.More());
    CHECK(freeze.Until() == until);

    CHECK(freeze.Ended(until));
    CHECK(!freeze.Ended(until));
    CHECK(!freeze.Until());
    CHECK(Steer(freeze, true, true, miner) == true);
    CHECK(miner.More());
}

// Any surprise, such as the counter off the plan, stops a Miner at work at once.
TEST_CASE("ASurpriseStopsTheMinerAtWork") {
    test::CapturedLog log;
    scan::RollFreeze freeze;
    auto miner = Miner(true);
    utc::Time now = utc::Now();
    freeze.Surprise("the counter is 481765121 where the plan had 481765120", now, &miner);
    CHECK(!miner.More());
    CHECK(freeze.Holds(now + scan::RollFreeze::Grace - utc::Seconds(1)));
    CHECK(!freeze.Holds(now + scan::RollFreeze::Grace));
    CHECK(log.Contains("surprise: the counter is 481765121 where the plan had 481765120; the Miner is held stopped until"));
}

// A login's first plan has no earlier choice to differ from: a shortfall it finds sets the Miner to work at once.
TEST_CASE("ALoginsFirstPlanNeedingTheMinerIsNoSurprise") {
    test::CapturedLog log;
    scan::RollFreeze freeze;
    auto miner = Miner(false);
    CHECK(Steer(freeze, true, std::nullopt, miner) == true);
    CHECK(miner.More());
    CHECK(!freeze.Until());
    CHECK(!log.Contains("surprise"));
}
