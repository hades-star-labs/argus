// The Shipment Drone (shipment_drone, shipment_plan::DroneStaging, ShipmentDuty with drones) on copies of the 17
// November 2026 login with the account's drone loadouts, with commands sent offline.
#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "lanes.hpp"
#include "rules.hpp"
#include "shipment_drone.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"

#include <algorithm>
#include <map>
#include <regex>
#include <set>
#include <thread>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace home_star = hades::pilot::home_star;
namespace shipment_plan = hades::pilot::shipment_plan;
namespace shipment_drone = hades::pilot::shipment_drone;
namespace warp_lanes = hades::pilot::warp_lanes;
namespace artifact_trip = hades::pilot::artifact_trip;
namespace utc = hades::pilot::utc;
using game::Object;
using hades::pilot::ShipmentDuty;
using hades::pilot::ShipmentRun;

namespace {

const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::ClassName LinkHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};

// The centre's holders, by object id: desert_lv1 (1) with moons 2 and 3, lava_lv1 (7) with moon 8.
constexpr int Desert = 1, DesertMoon = 2, DesertFarMoon = 3, Lava = 7, LavaMoon = 8;

void Drive(ShipmentDuty &duty, const test::Login &login, Object *star, double limitSeconds,
           const std::function<bool()> &until) {
    auto giveUp = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    utc::Ticks now{};
    for (int tick = 0;
         tick < limitSeconds * test::TicksPerSecond && std::chrono::steady_clock::now() < giveUp && !until(); tick++) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty.Step(star, login.player, now);
        if (tick % 20 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

std::set<int> Ids(const game::Refs &holders) {
    std::set<int> ids;
    for (Object *item : holders) ids.insert(objects::ObjectId(item));
    return ids;
}

bool IsOrdinary(Object *job) { return objects::Artifact(job) == nullptr; }

game::Refs Holders(Object *star, int64_t playerId) {
    game::Refs holders;
    for (Object *item : test::StaticObjects(star)) {
        if (objects::Owner(item) == playerId && objects::SupportsShipments(item) &&
            !game::IsA(item, LogicAsteroidField)) {
            holders.push_back(item);
        }
    }
    return holders;
}

struct PiledStar {
    game::Handle star;
    game::Refs reach;
};

// A day of shipments piled up; the centre's holders cleared of all but the drone's work and filled with it to one
// short of full from the shipments bound for them elsewhere; only keep shipments of other kinds left anywhere (a run's
// plan for all of them takes more memory than the test container has); then on to a moment when a centre holder one
// short of full has its planet make shipments within the drone's horizon.
PiledStar Piled(const test::Login &login, int keep) {
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    int64_t playerId = test::PlayerId(login.player);
    test::Play(star, 24 * 3600, [](double) {}, [] { return false; });
    auto reach = shipment_drone::Reach(star, playerId);
    auto ids = Ids(reach);
    auto holders = Holders(star, playerId);
    auto notWork = [&](Object *holder) {
        return [&, holder](Object *job) { return IsOrdinary(job) && !shipment_drone::IsWork(holder, job, ids); };
    };
    for (Object *holder : reach) test::RemoveJobs(objects::TradeJobs(holder), notWork(holder));
    for (Object *from : holders) {
        if (ids.count(objects::ObjectId(from))) continue;
        for (Object *job : test::Jobs(objects::TradeJobs(from))) {
            if (!IsOrdinary(job) || !ids.count(objects::Destination(job))) continue;
            Object *to = nullptr;
            int room = -1;
            for (Object *item : reach) {
                if (objects::ObjectId(item) == objects::Destination(job)) continue;
                int free = objects::MaxShipments(item) - objects::ShipmentSlotsUsed(item);
                if (objects::ShipmentSlotsUsed(item) < objects::MaxShipments(item) - 1 && free > room) {
                    to = item;
                    room = free;
                }
            }
            if (to) {
                test::RemoveJob(objects::TradeJobs(from), job);
                test::AddJob(objects::TradeJobs(to), job);
            }
        }
    }
    auto trim = [&] {
        int left = keep;
        for (Object *holder : holders) {
            if (ids.count(objects::ObjectId(holder))) continue;
            for (Object *job : test::Jobs(objects::TradeJobs(holder))) {
                if (IsOrdinary(job) && left-- <= 0) test::RemoveJob(objects::TradeJobs(holder), job);
            }
        }
        for (Object *holder : reach) test::RemoveJobs(objects::TradeJobs(holder), notWork(holder));
    };
    trim();
    test::Play(star, 3 * 3600, [](double) {}, [&] { return shipment_drone::AboutToFill(star, reach) != nullptr; });
    trim();
    REQUIRE(shipment_drone::AboutToFill(star, reach));
    REQUIRE(!shipment_drone::WorkIn(reach).empty());
    return {std::move(handle), reach};
}

int HexOf(Object *star, Object *item) { return objects::HexAt(star, objects::Position(item)); }

// The login's star with no ordinary shipment anywhere but `bound` new ones on the holders outside the centre, each
// bound for `destination` in the centre, and `lots` of the centre's own shipments for it: (holder, how many).
game::Handle Laid(const test::Login &login, int destination, int bound, std::vector<std::pair<int, int>> lots = {}) {
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    int64_t playerId = test::PlayerId(login.player);
    auto reach = Ids(shipment_drone::Reach(star, playerId));
    auto holders = Holders(star, playerId);
    std::sort(holders.begin(), holders.end(),
              [](Object *a, Object *b) { return objects::ObjectId(a) < objects::ObjectId(b); });
    for (Object *holder : holders) test::RemoveJobs(objects::TradeJobs(holder), IsOrdinary);
    for (Object *ship : test::Ships(star)) {
        if (objects::Owner(ship) == playerId) test::RemoveJobs(objects::CarriedJobs(ship), IsOrdinary);
    }
    int uid = 900000;
    game::Refs outside;
    for (Object *holder : holders) {
        if (!reach.count(objects::ObjectId(holder))) outside.push_back(holder);
    }
    for (int i = 0; i < bound; i++) {
        test::AddJob(objects::TradeJobs(outside[i % outside.size()]), test::NewShipment(uid++, destination, 100));
    }
    for (auto [holder, count] : lots) {
        for (int i = 0; i < count; i++) {
            test::AddJob(objects::TradeJobs(test::StaticObject(star, holder)),
                         test::NewShipment(uid++, destination, 100));
        }
    }
    return handle;
}

// Each shipment the plan unloads for the drone, with the holder it is unloaded at.
std::vector<std::pair<int, int>> DroneUnloads(const shipment_plan::Result &plan) {
    std::set<int> staged(plan.DroneStagedUids.begin(), plan.DroneStagedUids.end());
    std::vector<std::pair<int, int>> unloads;
    for (const auto &route : plan.Routes) {
        for (const auto &stop : route.Stops) {
            for (int uid : stop.Unload) {
                if (staged.count(uid)) unloads.emplace_back(uid, objects::ObjectId(plan.Nodes[stop.Node]));
            }
        }
    }
    return unloads;
}

std::set<int> HoldersOf(const std::vector<std::pair<int, int>> &unloads) {
    std::set<int> holders;
    for (const auto &entry : unloads) holders.insert(entry.second);
    return holders;
}

shipment_plan::Result PlanFor(const test::Login &login, Object *star, shipment_plan::DroneLayout layout, int hold,
                              int maxShipments = 8) {
    shipment_plan::DroneStaging drone;
    drone.Reach = Ids(shipment_drone::Reach(star, test::PlayerId(login.player)));
    drone.Stage = true;
    drone.Layout = layout;
    drone.Hold = hold;
    game::Handle copy(home_star::Copy(star));
    return shipment_plan::Plan(copy.Get(), test::PlayerId(login.player), maxShipments, std::nullopt, &drone);
}

int IndexOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    for (size_t i = 0; i < sent.size(); i++) {
        if (game::IsA(sent[i].Get(), type)) return (int)i;
    }
    return -1;
}

int CountOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    int count = 0;
    for (const auto &command : sent) count += game::IsA(command.Get(), type) ? 1 : 0;
    return count;
}

ShipmentDuty DroneDuty(Object *star, const test::Login &login, std::vector<game::Handle> *sent) {
    return ShipmentDuty(test::Sender(star, login.player, sent), false, true, false, true);
}

void NoProblems(const test::CapturedLog &log) {
    CHECK(!log.Contains("PROBLEM:"));
    CHECK(!log.Contains("LOCAL:"));
}

}  // namespace

TEST_CASE("TheReachWithNoWarpLaneIsTheCentreHex") {
    auto login = test::Load(test::DroneEvening);
    int64_t playerId = test::PlayerId(login.player);
    auto reach = shipment_drone::Reach(login.system, playerId);
    auto ids = Ids(reach);
    CHECK(std::vector<int>(ids.begin(), ids.end()) == std::vector<int>{1, 2, 3, 7, 8});
    for (Object *item : reach) CHECK(HexOf(login.system, item) == 1);
    Object *carrier = shipment_drone::Carrier(login.system, playerId);
    REQUIRE(carrier);
    CHECK(objects::ObjectId(carrier) == 249);
    CHECK(shipment_drone::LaunchHydrogen(login.system, carrier) == 1100);
}

// The user's strategy (17 and 23 November 2026): shipments bound for the centre are unloaded at a centre holder that
// is not their destination, for the drone to deliver with its bonus; shipments for one destination are kept together
// at one holder, since a drone trip loads at one holder only, for one destination
// (LogicTransportAutomation.UpdateDrone).
TEST_CASE("StagingGroupsShipmentsForADestinationAtOneHolder") {
    auto login = test::Load(test::DroneEvening);
    auto star = Laid(login, Desert, 5);
    auto plan = PlanFor(login, star.Get(), shipment_plan::DroneLayout::Grouped, 10);
    auto unloads = DroneUnloads(plan);
    CHECK(plan.DroneStaged == 5);
    CHECK(unloads.size() == 5);
    auto holders = HoldersOf(unloads);
    REQUIRE(holders.size() == 1);
    int holder = *holders.begin();
    CHECK(holder != Desert);
    CHECK(Ids(shipment_drone::Reach(star.Get(), test::PlayerId(login.player))).count(holder) == 1);
    std::set<int> unloaded;
    for (const auto &route : plan.Routes) {
        for (const auto &stop : route.Stops) unloaded.insert(stop.Unload.begin(), stop.Unload.end());
    }
    int credits = 0;
    for (const auto &shipment : plan.Shipments) credits += unloaded.count(shipment.Uid) ? 0 : shipment.Reward;
    CHECK(credits == plan.Credits);

    // A group already in the centre takes them, and none join the destination itself.
    auto seeded = Laid(login, Desert, 3, {{LavaMoon, 2}});
    auto joined = DroneUnloads(PlanFor(login, seeded.Get(), shipment_plan::DroneLayout::Grouped, 10));
    CHECK(joined.size() == 3);
    for (const auto &entry : joined) CHECK(entry.second == LavaMoon);

    // Spread over the holders with the most room, as with no rule to fill one first: four holders for five.
    auto spread = DroneUnloads(PlanFor(login, star.Get(), shipment_plan::DroneLayout::Spread, 10));
    CHECK(HoldersOf(spread).size() == 4);
}

// A group holds at most what the drone carries on one trip; the rest start another group.
TEST_CASE("AGroupHoldsNoMoreThanTheDronesHold") {
    auto login = test::Load(test::DroneEvening);
    auto star = Laid(login, Desert, 5);
    auto unloads = DroneUnloads(PlanFor(login, star.Get(), shipment_plan::DroneLayout::Grouped, 2));
    CHECK(unloads.size() == 5);
    std::map<int, int> groups;
    for (const auto &entry : unloads) groups[entry.second]++;
    std::vector<int> sizes;
    for (const auto &[holder, count] : groups) sizes.push_back(count);
    std::sort(sizes.rbegin(), sizes.rend());
    CHECK(sizes == std::vector<int>{2, 2, 1});
}

// Staging never fills a holder: each keeps a slot for its planet's next firing, which adds one shipment to the planet
// and to each of its moons (LogicShipmentGenerationComponent.GenerateShipments).
TEST_CASE("StagingNeverFillsAHolder") {
    auto login = test::Load(test::DroneEvening);
    auto star = Laid(login, Desert, 5);
    // Every centre holder but the destination two short of full: one shipment fits at each.
    for (Object *holder : shipment_drone::Reach(star.Get(), test::PlayerId(login.player))) {
        int id = objects::ObjectId(holder);
        if (id == Desert) continue;
        int uid = 910000 + id * 100;
        while (objects::ShipmentSlotsUsed(holder) < objects::MaxShipments(holder) - 2) {
            test::AddJob(objects::TradeJobs(holder), test::NewShipment(uid++, id == Lava ? LavaMoon : Lava, 100));
        }
    }
    for (auto layout : {shipment_plan::DroneLayout::Grouped, shipment_plan::DroneLayout::Spread}) {
        auto unloads = DroneUnloads(PlanFor(login, star.Get(), layout, 10));
        CHECK(unloads.size() == 4);
        std::map<int, int> groups;
        for (const auto &entry : unloads) groups[entry.second]++;
        for (const auto &[holder, count] : groups) CHECK(count == 1);
    }

    // With every centre holder full, nothing is staged.
    auto piled = Piled(login, 6);
    shipment_plan::DroneStaging drone;
    drone.Reach = Ids(piled.reach);
    drone.Stage = true;
    game::Handle copy(home_star::Copy(piled.star.Get()));
    auto none = shipment_plan::Plan(copy.Get(), test::PlayerId(login.player), 6, std::nullopt, &drone);
    CHECK(none.DroneStaged == 0);
}

// The Regrouped layout also moves the centre's own shipments into their destination's biggest group when that saves the
// drone a trip, but never ahead of a shipment going somewhere.
TEST_CASE("RegroupingMovesTheCentresOwnShipmentsIntoGroups") {
    auto login = test::Load(test::DroneEvening);
    auto star = Laid(login, Desert, 1, {{DesertMoon, 3}, {DesertFarMoon, 1}, {LavaMoon, 1}});
    auto plan = PlanFor(login, star.Get(), shipment_plan::DroneLayout::Regrouped, 10);
    CHECK(plan.DroneRegrouped == 2);
    CHECK(plan.DroneStaged == 1);
    for (const auto &entry : DroneUnloads(plan)) CHECK(entry.second == DesertMoon);

    // A move that saves no trip is not made: a group of the drone's hold is full.
    auto full = Laid(login, Desert, 1, {{DesertMoon, 2}, {DesertFarMoon, 1}});
    CHECK(PlanFor(login, full.Get(), shipment_plan::DroneLayout::Regrouped, 2).DroneRegrouped == 0);

    CHECK(PlanFor(login, star.Get(), shipment_plan::DroneLayout::Grouped, 10).DroneRegrouped == 0);

    // Room for one shipment only: the one going somewhere is taken, the moves wait.
    auto capped = PlanFor(login, star.Get(), shipment_plan::DroneLayout::Regrouped, 10, 1);
    CHECK(capped.DroneRegrouped == 0);
    CHECK(capped.DroneStaged == 1);
    CHECK(capped.LeftForLater == 0);
}

// The user's question for this build: the scan job's shipment duty with the drone (a run, the drone's transport moved
// into the centre, the launch and the drone's 20 minutes of work) leaves the star's counter where the same star left
// alone has it.
TEST_CASE("TheDroneAndItsRunsLeaveTheCounterAlone") {
    test::CapturedLog log;
    auto login = test::Load(test::DroneEvening);
    test::SetHydrogen(login.player, 5000);
    test::SetCredits(login.player, 0);
    auto piled = Piled(login, 4);
    Object *star = piled.star.Get();
    int64_t playerId = test::PlayerId(login.player);
    game::Handle baseline(home_star::Copy(star));
    int before = home_star::Counter(star);

    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star, 60 * 60, [&] { return duty.Done(); });
    REQUIRE_MESSAGE(duty.Done(), log.Text());
    CHECK_MESSAGE(CountOf(sent, ActivateModule) > 0, log.Text());
    CHECK(log.Contains("the shipment drone is out"));
    CHECK(duty.CreditsOnTheWay() > 0);
    // The hold the planner groups by is the hold of the drone the launch made.
    Object *live = shipment_drone::Live(star, playerId);
    REQUIRE(live);
    CHECK(test::TotalCapacityIncludingCbe(live) == shipment_drone::Hold(star, shipment_drone::Carrier(star, playerId)));
    test::Play(star, 21 * 60, [](double) {}, [&] { return shipment_drone::Live(star, playerId) == nullptr; });
    CHECK(shipment_drone::Live(star, playerId) == nullptr);
    CHECK(shipment_drone::WorkIn(piled.reach).empty());
    // On past the centre planet's shipments (due within the drone's 70 minute horizon at the start), so the counter
    // has rolled while the drone's work changed the centre's holders.
    test::Play(star, 75 * 60, [](double) {}, [] { return false; });
    while (test::CurrentSubtick(baseline.Get()) < test::CurrentSubtick(star)) test::Tick(baseline.Get(), 1);
    CHECK(home_star::Counter(star) > before);
    CHECK(home_star::Counter(baseline.Get()) == home_star::Counter(star));
    NoProblems(log);
}

namespace {

struct LanePiled {
    test::Login login;
    PiledStar piled;
    Object *hub, *other;
};

// The user's rules of 28 November 2026: a lapsed lane is linked again only when the drone is about to start and its
// work needs the sector the lane links, and only on stored hydrogen. A lane from the centre (hex 1) to hex 2, linked
// and then lapsed during the day of shipments.
LanePiled PiledWithLane(int hydrogen, int keep) {
    auto login = test::Load(test::DroneEvening);
    auto [hub, other] = test::Build(login, 1, 2);
    test::SetHydrogen(login.player, hydrogen);
    auto piled = Piled(login, keep);
    Object *star = piled.star.Get();
    int64_t playerId = test::PlayerId(login.player);
    Object *starHub = test::StaticObject(star, objects::ObjectId(hub));
    Object *starOther = test::StaticObject(star, objects::ObjectId(other));
    REQUIRE(warp_lanes::Lapsed(star, playerId).size() == 1);
    CHECK(std::any_of(piled.reach.begin(), piled.reach.end(), [&](Object *item) {
        return shipment_drone::SectorOf(star, item) == test::SectorOfHex(star, 2);
    }));
    auto work = shipment_drone::WorkIn(piled.reach);
    std::map<int, std::pair<game::Ref, int>> byHolder;
    for (const auto &[holder, job] : work) {
        auto &entry = byHolder[objects::ObjectId(holder)];
        entry.first = holder;
        entry.second++;
    }
    Object *target = nullptr;
    int most = -1;
    for (const auto &[id, entry] : byHolder) {
        if (entry.second > most) {
            target = entry.first;
            most = entry.second;
        }
    }
    REQUIRE(target);
    auto links = shipment_drone::LinksFor(star, playerId, shipment_drone::SectorOf(star, target), work);
    CHECK(links == std::vector<warp_lanes::Pair>{{starHub, starOther}});
    return {login, std::move(piled), starHub, starOther};
}

}  // namespace

TEST_CASE("TheDroneLinksALapsedLaneItsWorkNeedsJustBeforeItsLaunch") {
    test::CapturedLog log;
    auto lane = PiledWithLane(5000, 0);
    Object *star = lane.piled.star.Get();
    // Room in the credit storage for the drone's payout.
    test::SetCredits(lane.login.player, 0);
    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, lane.login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, lane.login, star, 60 * 60, [&] { return duty.Done(); });
    REQUIRE_MESSAGE(duty.Done(), log.Text());
    int link = IndexOf(sent, LinkHubs), launch = IndexOf(sent, ActivateModule);
    CHECK_MESSAGE((link >= 0 && launch > link), log.Text());
    CHECK(CountOf(sent, LinkHubs) == 1);
    CHECK(log.Contains("linking the warp lane between hub " + std::to_string(objects::ObjectId(lane.hub)) +
                       " in hex 1 and hub " + std::to_string(objects::ObjectId(lane.other)) +
                       " in hex 2 again for the shipment drone, for 400 hydrogen"));
    CHECK(log.Contains("the shipment drone is out"));
    CHECK(warp_lanes::IsActive(warp_lanes::Lane(lane.hub)));
    NoProblems(log);
}

// The user's rule of 29 November 2026: the only two hubs never linked are linked for the first time, as a lapsed lane
// is linked again, just before a launch whose work needs the sector they link.
TEST_CASE("TheDroneLinksTheOnlyTwoHubsNeverLinkedJustBeforeItsLaunch") {
    test::CapturedLog log;
    auto login = test::Load(test::DroneEvening);
    int64_t playerId = test::PlayerId(login.player);
    test::Hub(login.system, playerId, 1);
    test::Hub(login.system, playerId, 2);
    test::SetHydrogen(login.player, 5000);
    test::SetCredits(login.player, 0);
    auto piled = Piled(login, 0);
    Object *star = piled.star.Get();
    CHECK(std::any_of(piled.reach.begin(), piled.reach.end(), [&](Object *item) {
        return shipment_drone::SectorOf(star, item) == test::SectorOfHex(star, 2);
    }));
    auto pair = warp_lanes::FirstPair(star, playerId);
    REQUIRE(pair);
    auto [hub, other] = *pair;
    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star, 60 * 60, [&] { return duty.Done(); });
    REQUIRE_MESSAGE(duty.Done(), log.Text());
    int link = IndexOf(sent, LinkHubs), launch = IndexOf(sent, ActivateModule);
    CHECK_MESSAGE((link >= 0 && launch > link), log.Text());
    CHECK(CountOf(sent, LinkHubs) == 1);
    std::regex linked("linking the warp lane between hub " + std::to_string(objects::ObjectId(hub)) +
                      " in hex \\d+ and hub " + std::to_string(objects::ObjectId(other)) +
                      " in hex \\d+ for the first time for the shipment drone, for 400 hydrogen");
    CHECK(std::regex_search(log.Text(), linked));
    CHECK(log.Contains("the shipment drone is out"));
    CHECK(warp_lanes::IsActive(warp_lanes::Lane(hub)));
    NoProblems(log);
}

// Never crystals: with the hydrogen for the launch but not for the link as well, neither goes.
TEST_CASE("NoLinkOrLaunchWhenTheHydrogenCannotCoverBoth") {
    test::CapturedLog log;
    auto lane = PiledWithLane(1100 + 400 + 50 - 1, 0);
    Object *star = lane.piled.star.Get();
    test::SetCredits(lane.login.player, test::MaxCredits(lane.login.player));
    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, lane.login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, lane.login, star, 10 * 60, [&] { return duty.Done(); });
    REQUIRE_MESSAGE(duty.Done(), log.Text());
    // The check's artifact trip (a transport carrying an artifact, to the research station) goes as it always does.
    CHECK(CountOf(sent, LinkHubs) == 0);
    CHECK(CountOf(sent, ActivateModule) == 0);
    std::regex held(
        "not launching the shipment drone: .* but it takes 1100 hydrogen and 400 more to link the warp lane "
        "between hub \\d+ in hex 1 and hub \\d+ in hex 2 and \\d+ is spare");
    CHECK(std::regex_search(log.Text(), held));
}

// A launch takes only spare hydrogen: with too little, the drone waits and says why.
TEST_CASE("TheDroneWaitsForSpareHydrogen") {
    test::CapturedLog log;
    auto login = test::Load(test::DroneEvening);
    test::SetHydrogen(login.player, 600);
    auto piled = Piled(login, 0);
    Object *star = piled.star.Get();
    // A full credit storage: no run is planned, so the check comes straight to the drone.
    test::SetCredits(login.player, test::MaxCredits(login.player));
    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star, 10 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(CountOf(sent, ActivateModule) == 0);
    CHECK(std::regex_search(
        log.Text(), std::regex("not launching the shipment drone: .* but it takes 1100 hydrogen and \\d+ is spare")));
    CHECK(shipment_drone::Live(star, test::PlayerId(login.player)) == nullptr);
}

// The user's rule: between shipment checks, artifacts are looked at every 5 minutes, and a trip flies without moving
// the shipment check.
TEST_CASE("ArtifactsAreCheckedBetweenShipmentChecks") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    int64_t playerId = test::PlayerId(login.player);
    test::SetHydrogen(login.player, 1000);
    Object *transport = nullptr;
    for (Object *ship : artifact_trip::Transports(star, playerId)) {
        if (artifact_trip::ArtifactsAboard(ship) > 0) {
            transport = ship;
            break;
        }
    }
    REQUIRE(transport);
    Object *planet = nullptr;
    for (Object *item : test::StaticObjects(star)) {
        if (game::IsA(item, LogicPlanet) && objects::Owner(item) == playerId &&
            !shipment_drone::MoveTo(star, playerId, transport, item).Routes.empty() &&
            objects::ObjectId(item) != objects::DockedObjectId(transport)) {
            planet = item;
            break;
        }
    }
    REQUIRE(planet);
    auto move = shipment_drone::MoveTo(star, playerId, transport, planet);
    ShipmentRun run(
        move, test::Sender(star, login.player), [] { return utc::Seconds(1); }, [](const std::string &) {},
        utc::Ticks::zero());
    test::Play(star, 30 * 60, [&](double now) { run.Step(star, utc::Seconds(now)); }, [&] { return run.Done(); });
    CHECK(objects::DockedObjectId(transport) == objects::ObjectId(planet));
    Object *station = artifact_trip::Station(star, playerId);
    test::FreeResearchSlot(station);
    test::FreeResearchSlot(station);
    test::Tick(star, 1);

    ShipmentDuty duty(test::Sender(star, login.player), false, true, false, false);
    duty.Begin(utc::Minutes(60));
    Drive(duty, login, star, 15 * 60, [&] {
        return artifact_trip::ArtifactsAboard(transport) == 0 &&
               objects::DockedObjectId(transport) == objects::ObjectId(station) && !duty.Flying();
    });
    CHECK(objects::DockedObjectId(transport) == objects::ObjectId(station));
    CHECK(log.Contains("transport " + std::to_string(objects::ObjectId(transport)) +
                       " handed its artifact to the research station"));
    CHECK(!log.Contains("planning the shipment run"));
    CHECK(!duty.Done());
}

// The user's request of 24 November 2026: a run is planned as fitted (the Shipment Drone loadout, a hold of 2) and in
// the saved Shipments loadout (the Cargo Bay Extension), and flies in Shipments only when that plan earns more credits
// per hydrogen; the loadout goes on first, and the Shipment Drone loadout comes back once the transport is empty.
TEST_CASE("ARunGoesInTheShipmentsLoadoutOnlyWhenItEarnsMorePerHydrogen") {
    test::CapturedLog log;
    auto login = test::Load(test::DroneEvening);
    test::SetHydrogen(login.player, 5000);
    test::SetCredits(login.player, 0);
    auto piled = Piled(login, 8);
    Object *star = piled.star.Get();
    int64_t playerId = test::PlayerId(login.player);
    Object *carrier = shipment_drone::Carrier(star, playerId);
    std::vector<game::Handle> sent;
    ShipmentDuty duty = DroneDuty(star, login, &sent);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star, 60 * 60, [&] { return duty.Done(); });
    std::string text = log.Text();
    REQUIRE_MESSAGE(duty.Done(), text);
    std::smatch compared;
    std::regex pattern(
        R"(the run in the Shipments loadout: .*\(([\d.]+) a hydrogen\), as fitted .*\(([\d.]+) a hydrogen\): (.*))");
    REQUIRE_MESSAGE(std::regex_search(text, compared, pattern), text);
    bool shipmentsEarnsMore = std::stod(compared[1].str()) > std::stod(compared[2].str());
    std::string verdict = compared[3].str();
    verdict.erase(verdict.find_last_not_of(" \r\n\t") + 1);
    CHECK(verdict == (shipmentsEarnsMore ? "the Shipments loadout earns more" : "as fitted"));
    size_t at = compared.position(0);
    std::string id = std::to_string(objects::ObjectId(carrier));
    size_t refit = text.find("putting transport " + id + " in the Shipments loadout for this run", at);
    size_t over = text.find("the shipment run is over", at);
    if (shipmentsEarnsMore) {
        CHECK_MESSAGE((refit != std::string::npos && refit > at && over != std::string::npos && over > refit), text);
        CHECK_MESSAGE(
            text.find("putting transport " + id + " in the Shipment Drone loadout", over) != std::string::npos, text);
    } else {
        CHECK_MESSAGE(refit == std::string::npos, text);
        CHECK_MESSAGE((over != std::string::npos && over > at), text);
    }
    CHECK(shipment_drone::Carrier(star, playerId) == carrier);
    NoProblems(log);
}
