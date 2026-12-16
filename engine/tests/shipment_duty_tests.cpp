// The shared shipment part of a login (ShipmentDuty), stepped as the mining and scan jobs step it, on a copy of the
// mining visit of 15 November 2026 08:00:22Z, with commands sent offline. It plans on a background thread, so the loops
// also wait in real time.
#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "loadouts.hpp"
#include "research_duty.hpp"
#include "rules.hpp"
#include "scan_plan.hpp"
#include "shipment_drone.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"

#include <algorithm>
#include <regex>
#include <thread>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace home_star = hades::pilot::home_star;
namespace shipment_plan = hades::pilot::shipment_plan;
namespace shipment_drone = hades::pilot::shipment_drone;
namespace artifact_trip = hades::pilot::artifact_trip;
namespace miner_loadout = hades::pilot::miner_loadout;
namespace scan = hades::pilot::scan;
namespace utc = hades::pilot::utc;
using game::Object;
using hades::pilot::ResearchDuty;
using hades::pilot::ShipmentDuty;

namespace {

const game::ClassName DepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::FieldName FleetId{ReplaceModules, "m_fleetId"};
const game::ClassName ClaimRewards{"Logic", "Logic", "LogicCommandClaimResearchedArtifactRewards"};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LogicResearchComponent{"Logic", "Logic", "LogicResearchComponent"};
const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactLevel{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};
const game::FieldName ArtifactSlots{LogicArtifactDescription, "TransportSlotsUsed"};
const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::FieldName DestinationField{LogicTransportItem, "ShipmentDestinationObjectId"};

// Ticks the star and steps the duty until until() holds, for at most limit of game time and two minutes of real time.
utc::Ticks Drive(ShipmentDuty &duty, const test::Login &login, Object *star, double limitSeconds,
                 const std::function<bool()> &until, utc::Ticks start = {}) {
    auto giveUp = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    utc::Ticks now = start;
    for (int tick = 0;
         tick < limitSeconds * test::TicksPerSecond && std::chrono::steady_clock::now() < giveUp && !until(); tick++) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty.Step(star, login.player, now);
        if (tick % 20 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return now;
}

bool Any(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    return std::any_of(sent.begin(), sent.end(),
                       [&](const game::Handle &command) { return game::IsA(command.Get(), type); });
}

int CountOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    int count = 0;
    for (const auto &command : sent) count += game::IsA(command.Get(), type) ? 1 : 0;
    return count;
}

void NoProblems(const test::CapturedLog &log) {
    CHECK(!log.Contains("PROBLEM:"));
    CHECK(!log.Contains("LOCAL:"));
}

// Scan 7's evening star: both transports docked at the full research station, each with one artifact filling its hold.
Object *ResearchStation(Object *star, int64_t playerId) {
    Object *found = nullptr;
    for (Object *item : test::StaticObjects(star)) {
        if (game::IsA(item, LogicSpaceBuilding) && objects::Owner(item) == playerId &&
            test::Component(item, LogicResearchComponent)) {
            REQUIRE(!found);
            found = item;
        }
    }
    REQUIRE(found);
    return found;
}

game::Refs Transports(Object *star, int64_t playerId) {
    game::Refs transports;
    for (Object *ship : test::Ships(star)) {
        if (objects::Owner(ship) == playerId && objects::TradeCapacity(ship).second > 0) transports.push_back(ship);
    }
    return transports;
}

int64_t LengthSquared(objects::Vector2 a, objects::Vector2 b) {
    int64_t dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

}  // namespace

TEST_CASE("DryRunPlansAndSendsNothing") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), true, false, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(sent.empty());
    CHECK(log.Contains("not flying the shipment run (dry run)"));
}

// A plan still being worked out when the login ends is stopped, so its search no longer holds the memory the next
// login's plan is measured against (shipment_plan::MemoryLimit).
TEST_CASE("TheLoginsEndStopsThePlan") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    ShipmentDuty duty(test::Sender(star.Get(), login.player), false, false, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 5 * 60, [&] { return duty.PlanCancel() != nullptr; });
    const std::atomic<int> *plan = duty.PlanCancel();
    REQUIRE(plan);
    CHECK(plan->load() == 0);
    duty.End();
    CHECK(plan->load() != 0);
    CHECK(!duty.Planning());
}

TEST_CASE("NothingHappensBeforeItsTime") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    ShipmentDuty duty(test::Sender(star.Get(), login.player), false, false, false, false);
    duty.Begin(utc::Minutes(10));
    Drive(duty, login, star.Get(), 60, [] { return false; });
    CHECK(!duty.Done());
    CHECK(!log.Contains("planning the shipment run"));
}

TEST_CASE("FliesTheRunAndIsDoneWhenNothingWasLeftForLater") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, false, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 20 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(!duty.Flying());
    CHECK(Any(sent, DepartNow));
    CHECK(log.Contains("the shipment run is over"));
    NoProblems(log);
}

TEST_CASE("UntilNoneReadyChecksAgainAfterTheRun") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    ShipmentDuty duty(test::Sender(star.Get(), login.player), false, true, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(log.Contains("checking for shipments made during the run"));
    CHECK(log.Contains("no shipment run:"));
}

TEST_CASE("FinishWhilePlanningEndsAtOnceAndSendsNothing") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, true, false, false);
    duty.Begin(utc::Ticks::zero());
    duty.Step(star.Get(), login.player, utc::Seconds(1));
    CHECK(log.Contains("planning the shipment run"));
    duty.Finish();
    CHECK(duty.Done());
    Drive(duty, login, star.Get(), 30, [] { return false; }, utc::Seconds(1));
    CHECK(sent.empty());
}

TEST_CASE("FinishWhileFlyingCompletesTheRunAndStartsNoOther") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, true, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30 * 60, [&] { return duty.Flying(); });
    REQUIRE(duty.Flying());
    duty.Finish();
    CHECK(!duty.Done());
    Drive(duty, login, star.Get(), 20 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    size_t afterRun = sent.size();
    Drive(duty, login, star.Get(), 2 * 60, [] { return false; });
    CHECK(sent.size() == afterRun);
    CHECK(log.Contains("the shipment run is over"));
    CHECK(!log.Contains("checking for shipments made during the run"));
}

TEST_CASE("ARunFliesOnlyWhenItsCreditsFitInTheStorage") {
    test::CapturedLog log;
    auto login = test::Load(test::MineVisit);
    game::Handle star(home_star::Copy(login.system));
    int cap = test::MaxCredits(login.player);
    std::string capText = std::to_string(cap);
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, false, false, false);

    // A full storage: no plan is made.
    test::SetCredits(login.player, cap);
    duty.Begin(utc::Ticks::zero());
    duty.Step(star.Get(), login.player, utc::Seconds(1));
    CHECK(duty.Done());
    CHECK(log.Contains("no shipment run: the credit storage (" + capText + ") has room for 0"));
    CHECK(!log.Contains("planning the shipment run"));

    // Room, but research's credits on the way take it.
    test::SetCredits(login.player, cap - 7200);
    duty.Begin(utc::Ticks::zero());
    duty.Step(star.Get(), login.player, utc::Seconds(1), 7200);
    CHECK(duty.Done());
    CHECK(log.Contains("no shipment run: the credit storage (" + capText + ") has room for 0 with 7200 on the way"));
    CHECK(!log.Contains("planning the shipment run"));

    // Room for less than the run delivers: planned, not flown.
    test::SetCredits(login.player, cap - 100);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(sent.empty());
    CHECK(log.Contains("planning the shipment run"));
    CHECK(std::regex_search(log.Text(), std::regex("not flying the shipment run: it would bring \\d+ credits, and the "
                                                   "credit storage \\(" +
                                                   capText + "\\) has room for 100")));

    // Room for all of it: flown, its credits on the way until it is over. On a fresh copy of the star, since the plan
    // above let shipments pile up, and planning more of them takes longer than the test waits. Only Drive's two minutes
    // of real time bound the wait for the plan's thread, not game time.
    game::Handle fresh(home_star::Copy(login.system));
    ShipmentDuty flown(test::Sender(fresh.Get(), login.player, &sent), false, false, false, false);
    test::SetCredits(login.player, 0);
    flown.Begin(utc::Ticks::zero());
    Drive(flown, login, fresh.Get(), 6 * 3600, [&] { return flown.Flying(); });
    REQUIRE_MESSAGE(flown.Flying(), log.Text());
    std::string text = log.Text();
    std::regex delivered("delivered for (\\d+) credits");
    int planned = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), delivered); it != std::sregex_iterator(); ++it) {
        planned = std::stoi((*it)[1].str());
    }
    CHECK(planned > 100);
    CHECK(flown.CreditsOnTheWay() == planned);
    Drive(flown, login, fresh.Get(), 20 * 60, [&] { return flown.Done(); });
    CHECK(flown.Done());
    CHECK(flown.CreditsOnTheWay() == 0);
    CHECK(log.Contains("the shipment run is over"));
}

TEST_CASE("TransportsCarryingArtifactsWaitAtTheResearchStation") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    int64_t playerId = test::PlayerId(login.player);
    auto [fly, wait] = shipment_plan::Readiness(star.Get(), playerId);
    CHECK(!fly);
    CHECK(wait == "every transport carries an artifact for the research station (2)");

    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, true, false, false);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 10 * 60, [&] { return duty.Done(); });
    CHECK(duty.Done());
    CHECK(sent.empty());
    int station = objects::ObjectId(ResearchStation(star.Get(), playerId));
    for (Object *transport : Transports(star.Get(), playerId)) CHECK(objects::DockedObjectId(transport) == station);
}

// The drone's transport in the Shipments loadout after a run in it, docked with an empty hold, as on 18 November 2026
// at 21:38 NZ once refitted: a check puts it back in the Shipment Drone loadout, and afterwards it is the drone's
// carrier.
TEST_CASE("ACheckPutsAnEmptyTransportBackInTheShipmentDroneLoadout") {
    test::CapturedLog log;
    auto login = test::Load(test::BigArtifacts);
    game::Handle star(home_star::Copy(login.system));
    int64_t playerId = test::PlayerId(login.player);
    Object *transport = shipment_drone::Carrier(star.Get(), playerId);
    REQUIRE(transport);
    game::Handle shipments(test::NewRefit(
        transport, miner_loadout::Saved(login.player, transport, pilot::shipment_drone::ShipmentsLoadout)));
    REQUIRE(test::Sender(star.Get(), login.player)(shipments.Get()));
    test::Tick(star.Get(), 1);
    CHECK(shipment_drone::Carrier(star.Get(), playerId) == nullptr);
    CHECK(artifact_trip::Idle(transport));
    CHECK(test::Jobs(objects::CarriedJobs(transport)).empty());
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, false, false, true);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30, [&] { return shipment_drone::Carrier(star.Get(), playerId) != nullptr; });
    REQUIRE(CountOf(sent, ReplaceModules) == 1);
    for (const auto &command : sent) {
        if (game::IsA(command.Get(), ReplaceModules))
            CHECK(FleetId.Read<int>(command.Get()) == objects::ObjectId(transport));
    }
    CHECK(shipment_drone::Carrier(star.Get(), playerId) == transport);
}

// The user's request of 24 November 2026, where the bigger hold pays: the login's 9 slots of shipments wait at the
// holder nearest the drone's transport, all bound for the holder farthest from it without an artifact. In the Shipment
// Drone loadout the run shuttles them 2 at a time, 9 legs; in the Shipments loadout 6 at a time, 3 legs, for more
// credits per hydrogen even with the hydrogen the Cargo Bay Extension adds: the transport goes into Shipments, flies
// the run, and goes back into the Shipment Drone loadout once it is empty. (With 8, measured, the shuttle as fitted
// earned more.)
TEST_CASE("ARunWorthTheBiggerHoldFliesInTheShipmentsLoadout") {
    test::CapturedLog log;
    auto login = test::Load(test::BigArtifacts);
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    int64_t playerId = test::PlayerId(login.player);
    test::SetCredits(login.player, 0);
    test::SetHydrogen(login.player, 5000);
    Object *transport = shipment_drone::Carrier(star, playerId);
    REQUIRE(transport);
    game::Refs holders;
    for (Object *item : test::StaticObjects(star)) {
        if (artifact_trip::IsHolder(item, playerId) && objects::MaxShipments(item) > 0) holders.push_back(item);
    }
    Object *dock = *std::min_element(holders.begin(), holders.end(), [&](Object *a, Object *b) {
        return LengthSquared(objects::Position(a), objects::Position(transport)) <
               LengthSquared(objects::Position(b), objects::Position(transport));
    });
    Object *far = nullptr;
    int64_t farthest = -1;
    for (Object *item : holders) {
        if (item == dock) continue;
        auto jobs = test::Jobs(objects::TradeJobs(item));
        if (std::any_of(jobs.begin(), jobs.end(), [](Object *job) { return objects::Artifact(job) != nullptr; }))
            continue;
        int64_t distance = LengthSquared(objects::Position(item), objects::Position(dock));
        if (distance > farthest) {
            far = item;
            farthest = distance;
        }
    }
    REQUIRE(far);
    game::Refs ordinary;
    for (Object *item : holders) {
        for (Object *job : test::Jobs(objects::TradeJobs(item))) {
            if (!objects::Artifact(job) && objects::SlotsUsed(job) <= 2) ordinary.push_back(job);
        }
    }
    for (Object *holder : holders) {
        test::RemoveJobs(objects::TradeJobs(holder), [](Object *job) { return objects::Artifact(job) == nullptr; });
    }
    game::Refs moved;
    int slots = 0;
    for (Object *job : ordinary) {
        if (slots + objects::SlotsUsed(job) > 12) break;
        moved.push_back(job);
        slots += objects::SlotsUsed(job);
    }
    CHECK(slots == 9);
    for (Object *job : moved) {
        DestinationField.Write<int>(job, objects::ObjectId(far));
        test::AddJob(objects::TradeJobs(dock), job);
    }
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star, login.player, &sent), false, true, false, true);
    // Transport 333 already wears the Shipments loadout here; held out of runs as a brake would hold it, so the run is
    // the drone's transport's.
    shipment_plan::reserved::Add(333);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star, 30 * 60, [&] { return duty.Done(); });
    shipment_plan::reserved::Remove(333);
    std::string text = log.Text();
    REQUIRE_MESSAGE(duty.Done(), text);
    std::string id = std::to_string(objects::ObjectId(transport));
    size_t chosen = text.find("a hydrogen): the Shipments loadout earns more");
    size_t refit = text.find("putting transport " + id + " in the Shipments loadout for this run");
    size_t over = text.find("the shipment run is over");
    size_t back =
        text.find("putting transport " + id + " in the Shipment Drone loadout", over == std::string::npos ? 0 : over);
    const size_t none = std::string::npos;
    CHECK_MESSAGE((chosen != none && refit != none && over != none && back != none && refit > chosen && over > refit &&
                   back > over),
                  text);
    CHECK(
        miner_loadout::Wears(transport, miner_loadout::Saved(login.player, transport, pilot::shipment_drone::Loadout)));
    int left = 0;
    for (Object *job : test::Jobs(objects::TradeJobs(dock))) left += objects::Artifact(job) ? 0 : 1;
    CHECK_MESSAGE(left <= 2, text);
    NoProblems(log);
}

// A transport carrying anything stays as it is fitted: on 18 November 2026 at 14:21 NZ transport 250, with the Cargo
// Bay Extension and the Shipment Computer, carried an artifact for the research station (more than the Shipment Drone
// loadout's hold of 2), and 333 the strategic artifact; no transport is put in the Shipment Drone loadout.
TEST_CASE("ATransportCarryingCargoIsNotPutInTheShipmentDroneLoadout") {
    test::CapturedLog log;
    auto login = test::Load(test::StrategicAboard);
    game::Handle star(home_star::Copy(login.system));
    int64_t playerId = test::PlayerId(login.player);
    CHECK(shipment_drone::Carrier(star.Get(), playerId) == nullptr);
    CHECK(!test::Jobs(objects::CarriedJobs(test::Ship(star.Get(), 250))).empty());
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star.Get(), login.player, &sent), false, false, false, true);
    duty.Begin(utc::Ticks::zero());
    Drive(duty, login, star.Get(), 30, [&] { return duty.Done(); });
    CHECK(CountOf(sent, ReplaceModules) == 0);
    CHECK(pilot::strategic_artifact::Aboard(test::Ship(star.Get(), 333)));
}

// The strategic artifact (a level 1 artifact, strategic_artifact) is kept aboard for good, so it holds its transport
// back from no shipment run: the transport flies runs with the rest of its hold.
TEST_CASE("ATransportCarryingOnlyTheStrategicArtifactFliesShipments") {
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    int64_t playerId = test::PlayerId(login.player);
    Object *carrier = nullptr;
    for (Object *transport : Transports(star.Get(), playerId)) {
        if (shipment_plan::CarriesArtifact(transport)) {
            carrier = transport;
            break;
        }
    }
    REQUIRE(carrier);
    for (Object *job : test::Jobs(objects::CarriedJobs(carrier))) {
        if (!objects::IsArtifactButNotRelic(job)) continue;
        // As the account's: level 1, one slot of the hold (the 18 November 2026 login's, a Trade artifact on transport
        // 333).
        ArtifactLevel.Write<int>(objects::Artifact(job), 0);
        ArtifactSlots.Write<int>(objects::Artifact(job), 1);
        break;
    }
    CHECK(!shipment_plan::CarriesArtifact(carrier));
    CHECK(shipment_plan::Readiness(star.Get(), playerId).first);

    game::Handle copy(home_star::Copy(star.Get()));
    auto plan = shipment_plan::Plan(copy.Get(), playerId, 6);
    REQUIRE(!plan.Routes.empty());
    for (const auto &route : plan.Routes) CHECK(route.TransportId == objects::ObjectId(carrier));
    CHECK(plan.Delivered > 0);
}

// As the scan job steps it: research is collected when the first artifact finishes (9,622 s in), and the research
// station takes one transport's artifact. A run is then ready and its plan flies that transport only, while the other
// stays docked at the station with its artifact. The plan is capped at 6 shipments: the 16 waiting take more memory
// than the test container's 4 GB.
TEST_CASE("CollectedResearchFreesATransportAndOnlyThatOneIsPlanned") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    int64_t playerId = test::PlayerId(login.player);
    int station = objects::ObjectId(ResearchStation(star.Get(), playerId));
    // The recording's credit storage is full; collecting waits for room for the research's credits.
    test::SetCredits(login.player, test::MaxCredits(login.player) - ResearchDuty::DefaultPayout);
    std::vector<game::Handle> sent;
    ResearchDuty research(test::Sender(star.Get(), login.player, &sent), false);
    test::Play(
        star.Get(), 9622 + 120, [&](double now) { research.Step(star.Get(), login.player, utc::Seconds(now)); },
        [] { return false; });
    REQUIRE(sent.size() == 1);
    CHECK(game::IsA(sent[0].Get(), ClaimRewards));

    game::Refs waiting, freed;
    for (Object *transport : Transports(star.Get(), playerId)) {
        (shipment_plan::CarriesArtifact(transport) ? waiting : freed).push_back(transport);
    }
    REQUIRE(waiting.size() == 1);
    REQUIRE(freed.size() == 1);
    CHECK(objects::DockedObjectId(waiting[0]) == station);
    CHECK(objects::DockedObjectId(freed[0]) == station);
    CHECK(shipment_plan::Readiness(star.Get(), playerId).first);

    game::Handle copy(home_star::Copy(star.Get()));
    auto plan = shipment_plan::Plan(copy.Get(), playerId, 6);
    REQUIRE(!plan.Routes.empty());
    for (const auto &route : plan.Routes) CHECK(route.TransportId == objects::ObjectId(freed[0]));
    CHECK(plan.Delivered > 0);
}

// A plan made before a loadout swap is worn counts the old hold (a run planned for the Shipments loadout's 6 then flown
// in the Shipment Drone loadout's 2 had a load refused on 19 November 2026): after the swap is sent, the duty sends and
// plans nothing, and counts as busy, until the transport wears it.
TEST_CASE("NothingIsPlannedUntilTheTransportWearsTheLoadoutSent") {
    test::CapturedLog log;
    auto login = test::Load(test::BigArtifacts);
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    // The drone's transport in the Shipments loadout, docked and empty, so the check puts the Shipment Drone loadout
    // back.
    Object *carrier = shipment_drone::Carrier(star, test::PlayerId(login.player));
    REQUIRE(carrier);
    game::Handle shipments(
        test::NewRefit(carrier, miner_loadout::Saved(login.player, carrier, pilot::shipment_drone::ShipmentsLoadout)));
    REQUIRE(test::Sender(star, login.player)(shipments.Get()));
    test::Tick(star, 1);
    std::vector<game::Handle> sent;
    ShipmentDuty duty(test::Sender(star, login.player, &sent), false, false, false, true);
    duty.Begin(utc::Ticks::zero());
    utc::Ticks now{};
    for (int tick = 0; tick < 30 * test::TicksPerSecond && !Any(sent, ReplaceModules); tick++) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty.Step(star, login.player, now);
    }
    REQUIRE(!sent.empty());
    REQUIRE(game::IsA(sent.back().Get(), ReplaceModules));
    size_t sentBefore = sent.size();
    Object *transport = test::Ship(star, FleetId.Read<int>(sent.back().Get()));
    auto droneLoadout = [&] { return miner_loadout::Saved(login.player, transport, pilot::shipment_drone::Loadout); };
    CHECK(!miner_loadout::Wears(transport, droneLoadout()));

    // The duty stepped on without the star ticking, so the swap does not run.
    for (int step = 0; step < 20 * test::TicksPerSecond; step++) {
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty.Step(star, login.player, now);
        REQUIRE(duty.Busy());
    }
    CHECK(sent.size() == sentBefore);
    CHECK(!log.Contains("planning the shipment run"));

    test::Tick(star, 1);
    CHECK(miner_loadout::Wears(transport, droneLoadout()));
    Drive(duty, login, star, 20 * 60, [&] { return duty.Done(); }, now);
    CHECK(duty.Done());
    CHECK(!duty.Busy());
    NoProblems(log);
}

// The scan job's wait for shipment work (PlanWait): a plan that is due waits while the work is under way, at most
// HoldLimit, and goes ahead at once when nothing is due or nothing is under way.
TEST_CASE("ADuePlanWaitsForShipmentWorkAtMostTheHoldLimit") {
    test::CapturedLog log;
    scan::PlanWait wait;
    utc::Time at = *utc::ParseIso("2026-11-19T02:07:16Z");
    utc::Ticks limit = scan::PlanWait::HoldLimit;
    CHECK(!wait.Hold(false, true, at));
    CHECK(!wait.Hold(true, false, at));
    CHECK(wait.Hold(true, true, at));
    CHECK(wait.Hold(true, true, at + limit - utc::Seconds(1)));
    CHECK(!wait.Hold(true, true, at + limit));
    CHECK(log.Contains("the shipment work is still under way after 15 min: planning now"));
    CHECK(!wait.Hold(false, true, at + limit));
    CHECK(wait.Hold(true, true, at + limit + utc::Seconds(1)));
}
