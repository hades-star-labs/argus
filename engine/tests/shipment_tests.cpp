// The shipment planner (shipment_plan) and the run that flies its plan (ShipmentRun), on the mining visit of 15
// November 2026 08:00:22Z, whose live run delivered everything it planned (tooling/watcher-tests/ShipmentTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "shipment_drone.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"

#include <map>
#include <set>

using namespace hades;
namespace objects = hades::watcher::objects;
namespace home_star = hades::watcher::home_star;
namespace shipment_plan = hades::watcher::shipment_plan;
namespace shipment_drone = hades::watcher::shipment_drone;
namespace utc = hades::watcher::utc;
using hades::watcher::ShipmentRun;

namespace {

const game::ClassName Waypoint{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::ClassName DepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};

struct Planned {
    test::Login login;
    game::Handle copy;
    shipment_plan::Result plan;
};

Planned Plan(int maxShipments = shipment_plan::MaxShipments) {
    auto login = test::Load(test::MineVisit);
    game::Handle copy(home_star::Copy(login.system));
    game::Handle planCopy(home_star::Copy(copy.Get()));
    auto plan = shipment_plan::Plan(planCopy.Get(), test::PlayerId(login.player), maxShipments);
    return {login, std::move(copy), plan};
}

std::set<int> Staged(const shipment_plan::Result &plan) {
    std::set<int> staged;
    for (const auto &route : plan.Routes) {
        for (const auto &stop : route.Stops) staged.insert(stop.Unload.begin(), stop.Unload.end());
    }
    return staged;
}

game::Refs Jobs(game::List<game::Object *> *list) {
    return list ? objects::ListItems(list, "jobs") : game::Refs{};
}

void Fly(Planned &planned, ShipmentRun &run, double seconds) {
    game::Object *copy = planned.copy.Get();
    test::Play(copy, seconds, [&](double now) { run.Step(copy, utc::Seconds(now)); }, [&] { return run.Done(); });
}

std::string Join(const std::vector<int> &values) {
    std::string text;
    for (int value : values) text += (text.empty() ? "" : ",") + std::to_string(value);
    return text;
}

void SearchCase(int maxShipments, int64_t hydrogenFP3) {
    auto login = test::Load(test::HoldersFull);
    game::Object *system = login.system;
    int64_t playerId = test::PlayerId(login.player);
    shipment_plan::DroneStaging drone;
    for (game::Object *item : shipment_drone::Reach(system, playerId)) drone.Reach.insert(objects::ObjectId(item));
    drone.Hold = shipment_drone::Hold(system, shipment_drone::Carrier(system, playerId));
    drone.Stage = true;
    game::Handle copy(home_star::Copy(system));
    auto plan = shipment_plan::Plan(copy.Get(), playerId, maxShipments, std::nullopt, &drone);
    CHECK(plan.Shipments.size() == (size_t)maxShipments);
    CHECK(plan.FuelFP3 + plan.LaterFuelFP3 == hydrogenFP3);
}

}  // namespace

// The search is exact: on a developed star it finds the cheapest run's hydrogen, flown and later, as a search tracking
// each shipment on its own finds it on the same legs (151,686, 164,426 and 196,171 thousandths), planned as the
// shipment duty plans it, with the drone's staging. The star's lane from hex 1 to hex 2 is active, so legs it shortens
// are costed through it (lane_route).
TEST_CASE("TheSearchFindsTheCheapestRunOnADevelopedStar") {
    SUBCASE("8 shipments") { SearchCase(8, 151686); }
    SUBCASE("10 shipments") { SearchCase(10, 164426); }
    SUBCASE("12 shipments") { SearchCase(12, 196171); }
}

TEST_CASE("ReadinessMatchesTheVisit") {
    auto login = test::Load(test::MineVisit);
    auto [fly, wait] = shipment_plan::Readiness(login.system, test::PlayerId(login.player));
    CHECK(fly == "13 slots of shipments wait, a full hold of 5");
    CHECK(!wait);
}

// The visit's plan in shipments and hydrogen. Two routes cost the same hydrogen here, and the search takes the one that
// leaves shipment 400 (209 credits) nearer its destination where the visit left shipment 383 (214): 2,314 credits
// delivered against the visit's 2,309.
TEST_CASE("PlanMatchesTheOneTheVisitFlew") {
    auto planned = Plan();
    const auto &plan = planned.plan;
    CHECK(plan.Shipments.size() == 14);
    CHECK(plan.Delivered == 12);
    CHECK(plan.Staged == 2);
    CHECK(plan.Credits == 2314);
    int unit = objects::FuelFPUnit();
    CHECK((plan.FuelFP3 + unit - 1) / unit == 243);
    CHECK(plan.Routes.size() == 1);
    CHECK(plan.LeftForLater == 0);
}

TEST_CASE("EveryShipmentIsDeliveredOrStagedOnceAndCreditsAreTheDeliveredRewards") {
    auto planned = Plan();
    const auto &plan = planned.plan;
    auto staged = Staged(plan);
    int delivered = 0, credits = 0;
    for (const auto &shipment : plan.Shipments) {
        if (staged.count(shipment.Uid)) continue;
        delivered++;
        credits += shipment.Reward;
    }
    CHECK((int)staged.size() == plan.Staged);
    CHECK(delivered == plan.Delivered);
    CHECK(credits == plan.Credits);
    int64_t fuel = 0;
    for (const auto &route : plan.Routes) fuel += route.FuelFP3;
    CHECK(fuel == plan.FuelFP3);
}

TEST_CASE("RouteLoadsEachShipmentAtItsHolderKeepsWithinTheHoldAndEndsEmpty") {
    auto planned = Plan();
    const auto &plan = planned.plan;
    std::map<int, shipment_plan::Shipment> byUid;
    for (const auto &shipment : plan.Shipments) byUid.emplace(shipment.Uid, shipment);
    for (const auto &route : plan.Routes) {
        game::Object *ship = test::Ship(planned.login.system, route.TransportId);
        int hold = objects::TradeCapacity(ship).second;
        std::set<int> aboard, loaded;
        for (game::Object *job : Jobs(objects::CarriedJobs(ship))) {
            if (byUid.count(objects::ShipmentUid(job))) aboard.insert(objects::ShipmentUid(job));
        }
        for (const auto &stop : route.Stops) {
            std::erase_if(aboard, [&](int uid) { return byUid.at(uid).Destination == stop.Node; });
            for (int uid : stop.Unload) {
                CHECK_MESSAGE(aboard.erase(uid) == 1, uid << " is unloaded at node " << stop.Node << " without being aboard");
            }
            for (int uid : stop.Load) {
                CHECK(byUid.at(uid).Origin == stop.Node);
                CHECK_MESSAGE(loaded.insert(uid).second, uid << " is loaded twice");
                aboard.insert(uid);
            }
            int slots = 0;
            for (int uid : aboard) slots += byUid.at(uid).Slots;
            CHECK_MESSAGE(slots <= hold, "over the hold of " << hold << " after node " << stop.Node);
        }
        CHECK(aboard.empty());
    }
}

TEST_CASE("PlanningTwiceGivesTheSameRoute") {
    auto planned = Plan();
    game::Handle again(home_star::Copy(planned.copy.Get()));
    auto second = shipment_plan::Plan(again.Get(), test::PlayerId(planned.login.player));
    CHECK(second.FuelFP3 == planned.plan.FuelFP3);
    REQUIRE(planned.plan.Routes.size() == 1);
    REQUIRE(second.Routes.size() == 1);
    auto stops = [](const shipment_plan::Route &route) {
        std::vector<std::tuple<int, std::string, std::string>> rows;
        for (const auto &stop : route.Stops) rows.emplace_back(stop.Node, Join(stop.Load), Join(stop.Unload));
        return rows;
    };
    CHECK(stops(planned.plan.Routes[0]) == stops(second.Routes[0]));
}

TEST_CASE("CapTakesThatManyAndLeavesTheRestForLater") {
    auto planned = Plan(4);
    CHECK(planned.plan.Shipments.size() <= 4);
    CHECK((int)planned.plan.Shipments.size() + planned.plan.LeftForLater == 14);
}

TEST_CASE("APassedDeadlineStopsTheSearch") {
    auto login = test::Load(test::MineVisit);
    game::Handle copy(home_star::Copy(login.system));
    std::string message;
    try {
        shipment_plan::Plan(copy.Get(), test::PlayerId(login.player), shipment_plan::MaxShipments,
                            std::chrono::system_clock::now() - std::chrono::seconds(1));
    } catch (const shipment_plan::Canceled &stopped) {
        message = stopped.what();
    }
    CHECK(message == "ran out of time");
}

TEST_CASE("TheRunFliesThePlanOfflineAndDeliversEverything") {
    auto planned = Plan();
    game::Object *copy = planned.copy.Get();
    std::vector<game::Handle> sent;
    std::vector<std::string> lines;
    ShipmentRun run(planned.plan, test::Sender(copy, planned.login.player, &sent), [] { return utc::Seconds(1); },
                    [&lines](const std::string &line) { lines.push_back(line); }, utc::Ticks::zero());
    Fly(planned, run, 20 * 60);

    CHECK_MESSAGE(run.Done(), "the run finished within 20 minutes");
    for (const auto &line : lines) CHECK_MESSAGE(line.find("PROBLEM:") == std::string::npos, line);
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string &line) {
        const std::string end = "has finished its run";
        return line.size() >= end.size() && line.compare(line.size() - end.size(), end.size(), end) == 0;
    }));
    auto staged = Staged(planned.plan);
    std::set<int> stillAround;
    for (game::Object *holder : test::StaticObjects(copy)) {
        for (game::Object *job : Jobs(objects::TradeJobs(holder))) stillAround.insert(objects::ShipmentUid(job));
    }
    for (game::Object *ship : test::Ships(copy)) {
        for (game::Object *job : Jobs(objects::CarriedJobs(ship))) stillAround.insert(objects::ShipmentUid(job));
    }
    for (const auto &shipment : planned.plan.Shipments) {
        CHECK(staged.count(shipment.Uid) == stillAround.count(shipment.Uid));
    }
}

TEST_CASE("EveryLegStartsWithDepartNow") {
    auto planned = Plan();
    game::Object *copy = planned.copy.Get();
    std::vector<game::Handle> sent;
    ShipmentRun run(planned.plan, test::Sender(copy, planned.login.player, &sent), [] { return utc::Seconds(1); },
                    [](const std::string &) {}, utc::Ticks::zero());
    Fly(planned, run, 20 * 60);

    game::Refs legs;
    for (const auto &command : sent) {
        if (game::IsA(command.Get(), Waypoint) || game::IsA(command.Get(), DepartNow)) legs.push_back(command.Get());
    }
    REQUIRE(!legs.empty());
    REQUIRE(legs.size() % 2 == 0);
    for (size_t i = 0; i < legs.size(); i += 2) {
        CHECK(game::IsA(legs[i], Waypoint));
        CHECK(game::IsA(legs[i + 1], DepartNow));
    }
}

TEST_CASE("RunStopsWithALocalErrorWhenTheClientWillNotSend") {
    auto planned = Plan();
    std::vector<std::string> lines;
    ShipmentRun run(planned.plan, [](game::Object *) { return false; }, [] { return utc::Seconds(1); },
                    [&lines](const std::string &line) { lines.push_back(line); }, utc::Ticks::zero());
    Fly(planned, run, 2 * 60);
    CHECK(run.Done());
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string &line) {
        return line.rfind("LOCAL: the client would not send", 0) == 0;
    }));
}
