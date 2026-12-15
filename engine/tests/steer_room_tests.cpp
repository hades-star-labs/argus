// The free levers' room (scan::SteerRoom, the dashboard's Scan steering panel), on the login of 18 November 2026 at
// 14:21 NZ with the strategic artifact aboard transport 333: the counters at a finish some hours on that the brake and
// the Miner can bring, against the star left alone with the Miner stopped (tooling/watcher-tests/SteerRoomTests.cs).
#include <doctest.h>

#include "artifact_brake.hpp"
#include "fixture.hpp"
#include "home_star.hpp"
#include "scan_plan.hpp"

#include <algorithm>
#include <set>

using namespace hades;
namespace scan = hades::watcher::scan;
namespace utc = hades::watcher::utc;
namespace artifact_brake = hades::watcher::artifact_brake;

namespace {

int AtFinish(const test::Login &login, int ticks, const std::optional<artifact_brake::Plan> &brake = std::nullopt) {
    scan::Braking braking;
    if (brake) braking = std::make_pair(*brake, login.player);
    auto rolls = scan::ForecastRolls(login.system, ticks, login.player, braking, false);
    return watcher::home_star::Counter(login.system) +
           (int)std::count_if(rolls.begin(), rolls.end(), [&](int roll) { return roll < ticks; });
}

std::vector<scan::LeverOption> Room(const test::Login &login, int ticks, const std::optional<artifact_brake::Plan> &brake,
                                    bool mining, int span, utc::Time now) {
    return scan::SteerRoom(login.system, login.player, ticks, watcher::home_star::Counter(login.system), brake, mining,
                           false, span, now);
}

}  // namespace

TEST_CASE("WithNoBrakeUnderWayEachParkTakesRollsOut") {
    auto login = test::Load(test::StrategicAboard);
    int ticks = 6 * 3600 * test::TicksPerSecond;
    utc::Time now = utc::Now();
    int alone = AtFinish(login, ticks);
    auto room = Room(login, ticks, std::nullopt, false, 3, now);
    CHECK(std::any_of(room.begin(), room.end(), [&](const auto &option) { return option.Counter == alone - 1; }));
    for (const auto &option : room) {
        CHECK(option.Lever == scan::LeverBrake);
        CHECK(option.Counter < alone);
        CHECK(option.How == "park the artifact");
        CHECK(option.Until > now);
    }
}

// From a login with the Miner idle and the star almost mined out, over 36 hours: each spell of the Miner that adds
// rolls brings a counter past the star left alone, the shortest spell kept for each.
TEST_CASE("TheMinerKeptAtWorkAddsRolls") {
    auto login = test::Load(test::IdleMiner);
    int ticks = 36 * 3600 * test::TicksPerSecond;
    utc::Time now = utc::Now();
    int alone = AtFinish(login, ticks);
    auto room = Room(login, ticks, std::nullopt, true, 10, now);
    std::vector<scan::LeverOption> miner;
    for (const auto &option : room) {
        if (option.Lever == scan::LeverMiner) miner.push_back(option);
    }
    REQUIRE(!miner.empty());
    std::set<int> counters;
    for (const auto &option : miner) {
        CHECK(option.Counter > alone);
        CHECK(option.How.rfind("keep the Miner at work", 0) == 0);
        CHECK(option.Until > now);
        counters.insert(option.Counter);
    }
    CHECK(counters.size() == miner.size());
}

// A brake chosen for two rolls and not yet parked: calling it off or picking the artifact up after its first firing
// gives rolls back, and keeping it on past its pickup takes more out, each until a minute before the first firing it
// treats differently.
TEST_CASE("ABrakeUnderWayCanBeCalledOffPickedUpSoonerOrKeptOnLonger") {
    auto login = test::Load(test::StrategicAboard);
    int ticks = 12 * 3600 * test::TicksPerSecond;
    utc::Time now = utc::Now();
    auto plan = artifact_brake::Choose(login.system, login.player, 2, ticks, now);
    REQUIRE(plan);
    int braked = AtFinish(login, ticks, plan);
    auto room = Room(login, ticks, plan, false, 3, now);
    for (const auto &option : room) CHECK(option.Lever == scan::LeverBrake);
    int alone = AtFinish(login, ticks);
    CHECK(std::any_of(room.begin(), room.end(), [&](const auto &option) {
        return option.Counter == alone && option.How == "call the brake off" && option.Until < plan->PickupAt;
    }));
    CHECK(std::any_of(room.begin(), room.end(), [&](const auto &option) {
        return option.Counter > braked && option.How == "pick the artifact up sooner" && option.Until < plan->PickupAt;
    }));
    CHECK(std::any_of(room.begin(), room.end(), [&](const auto &option) {
        return option.Counter < braked && option.How == "keep the artifact on longer" && option.Until > plan->PickupAt;
    }));
}
