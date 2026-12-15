// Artifacts taken to the research station (artifact_trip, flown by ShipmentDuty), and what an artifact left on a
// planet does to the star's counter, on copies of scan 7's evening dry run (16 November 2026): the research station
// full, both transports docked there each carrying one artifact, its credit storage full
// (tooling/watcher-tests/ArtifactTripTests.cs).
#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "loadouts.hpp"
#include "rules.hpp"
#include "scan_plan.hpp"
#include "shipment_drone.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"

#include <algorithm>
#include <memory>
#include <thread>

using namespace hades;
namespace objects = hades::watcher::objects;
namespace home_star = hades::watcher::home_star;
namespace shipment_plan = hades::watcher::shipment_plan;
namespace shipment_drone = hades::watcher::shipment_drone;
namespace artifact_trip = hades::watcher::artifact_trip;
namespace strategic_artifact = hades::watcher::strategic_artifact;
namespace miner_loadout = hades::watcher::miner_loadout;
namespace scan = hades::watcher::scan;
namespace utc = hades::watcher::utc;
using hades::watcher::ShipmentDuty;
using hades::watcher::ShipmentRun;
using game::Object;

namespace {

const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::MethodName IsRushActive{LogicCapitalShip, "IsRushActive", 3};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName NewWaypoint{WaypointCommand, ".ctor", 3};
const game::MethodName FuelFromEndOfRoute{WaypointCommand, "GetFuelCostFP3_FromEndOfRouteToNewWaypoint", 5};
const game::FieldName WaypointFleet{WaypointCommand, "m_fleetId"};
const game::FieldName CommandPlayerId{watcher::names::LogicCommand, "m_playerId"};
const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::MethodName NewLoad{LoadJob, ".ctor", 2};
const game::FieldName LoadUids{LoadJob, "m_jobUids"};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::MethodName NewUnload{UnloadJob, ".ctor", 2};
const game::FieldName UnloadUids{UnloadJob, "m_jobUids"};
const game::ClassName DepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};
const game::MethodName NewDepartNow{DepartNow, ".ctor", 1};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::ClassName LogicStaticObject{"Logic", "Logic", "LogicStaticObject"};
const game::MethodName HasArtifactMethod{LogicStaticObject, "HasArtifact", 0};
const game::MethodName CanGenerateShipmentsNow{LogicStaticObject, "CanGenerateShipmentsNow", 0};
const game::MethodName GetShipmentGenerationPeriod{LogicPlanet, "GetShipmentGenerationPeriod", 1};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ActivateCooldownTimer{LogicModule, "ActivateCooldownTimer"};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactLevel{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};

using Send = std::function<bool(Object *)>;

bool HasArtifact(Object *holder) { return game::Run<bool>(HasArtifactMethod, holder); }

int CountOf(const std::string &text, const std::string &part) {
    int count = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) count++;
    return count;
}

bool AnyOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    return std::any_of(sent.begin(), sent.end(), [&](const game::Handle &command) { return game::IsA(command.Get(), type); });
}

void NoProblems(const test::CapturedLog &log) {
    CHECK(!log.Contains("PROBLEM:"));
    CHECK(!log.Contains("LOCAL:"));
}

// Ticks the star and steps the duty until until() holds, for at most limit of game time and two minutes of real time.
void Drive(ShipmentDuty &duty, Object *player, Object *star, double limitSeconds, const std::function<bool()> &until) {
    auto giveUp = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    utc::Ticks now{};
    for (int tick = 0; tick < limitSeconds * test::TicksPerSecond && std::chrono::steady_clock::now() < giveUp && !until();
         tick++) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty.Step(star, player, now);
        if (tick % 20 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

game::Handle Leg(Object *star, Object *player, Object *ship, Object *to) {
    int fuel = 0, discount = 0;
    game::Run<bool>(IsRushActive, ship, star, objects::ObjectId(to), &discount);
    if (!game::RunStatic<bool>(FuelFromEndOfRoute, ship, to, (uint8_t)0, &fuel, discount)) return {};
    Object *command = WaypointCommand.Get().CreateNewInstance();
    game::Handle leg(command);
    game::Run<void>(NewWaypoint, command, ship, to, fuel);
    CommandPlayerId.Write<int64_t>(command, test::PlayerId(player));
    if (!objects::IsValidForPlayer(command, player) || !objects::IsValidForSolarSystem(command, star, test::PlayerId(player))) {
        return {};
    }
    return leg;
}

game::Handle JobCommand(const game::ClassName &type, const game::MethodName &ctor, const game::FieldName &uids, Object *ship,
                        Object *holder, const std::vector<int> &jobs) {
    Object *command = type.Get().CreateNewInstance();
    game::Handle handle(command);
    game::Run<void>(ctor, command, ship, holder);
    uids.Write<Object *>(command, objects::NewIntList(jobs));
    return handle;
}

Object *FirstArtifactJob(Object *ship) {
    for (Object *job : test::Jobs(objects::CarriedJobs(ship))) {
        if (objects::IsArtifactButNotRelic(job)) return job;
    }
    FAIL("no artifact aboard");
    return nullptr;
}

// A transport carrying an artifact, and the planet with the most room for it that it can fly to directly. The player
// is given hydrogen to spare for every flight.
std::pair<game::Ref, game::Ref> Spot(Object *star, Object *player) {
    test::SetHydrogen(player, 1000);
    int64_t playerId = test::PlayerId(player);
    Object *transport = nullptr;
    for (Object *ship : artifact_trip::Transports(star, playerId)) {
        if (artifact_trip::ArtifactsAboard(ship) > 0) {
            transport = ship;
            break;
        }
    }
    REQUIRE(transport);
    int slots = objects::SlotsUsed(FirstArtifactJob(transport));
    Object *best = nullptr;
    for (Object *item : test::StaticObjects(star)) {
        if (!game::IsA(item, LogicPlanet) || objects::Owner(item) != playerId) continue;
        if (objects::FreeOutpostCapacity(item) < slots || !Leg(star, player, transport, item)) continue;
        // In id order already: the first with the most room wins.
        if (!best || objects::FreeOutpostCapacity(item) > objects::FreeOutpostCapacity(best)) best = item;
    }
    REQUIRE(best);
    return {transport, best};
}

// Flies the transport to the holder with the game's commands, as a player would, and waits until it is docked.
void Fly(Object *star, Object *player, Object *ship, Object *to) {
    Send send = test::Sender(star, player);
    game::Handle leg = Leg(star, player, ship, to);
    REQUIRE(leg);
    REQUIRE(send(leg.Get()));
    bool departed = false;
    Object *travel = objects::TravelComponent(ship);
    test::Play(
        star, 30 * 60,
        [&](double) {
            if (!departed && objects::IsPreparingToDepart(travel)) {
                Object *command = DepartNow.Get().CreateNewInstance();
                game::Handle depart(command);
                game::Run<void>(NewDepartNow, command, ship);
                departed = send(command);
            }
        },
        [&] {
            auto *waypoints = objects::Waypoints(ship);
            return departed && objects::DockedObjectId(ship) == objects::ObjectId(to) && !objects::IsTravelling(travel) &&
                   !objects::IsPreparingToDepart(travel) && (!waypoints || waypoints->size == 0);
        });
    REQUIRE(objects::DockedObjectId(ship) == objects::ObjectId(to));
}

game::Handle UnloadArtifact(Object *ship, Object *planet) {
    return JobCommand(UnloadJob, NewUnload, UnloadUids, ship, planet, {objects::ShipmentUid(FirstArtifactJob(ship))});
}

// Flies the transport to the planet and unloads its artifact there.
void Park(Object *star, Object *player, Object *ship, Object *planet) {
    Fly(star, player, ship, planet);
    game::Handle unload = UnloadArtifact(ship, planet);
    REQUIRE(test::Sender(star, player)(unload.Get()));
    test::Play(star, 5, [](double) {}, [&] { return HasArtifact(planet); });
    REQUIRE(HasArtifact(planet));
    CHECK(artifact_trip::ArtifactsAboard(ship) == 0);
}

// Two slots freed as collecting would: the transport still docked at the station hands its artifact into one at once,
// which leaves one free for a trip.
void FreeOneSlotForATrip(Object *star, int64_t playerId) {
    Object *station = artifact_trip::Station(star, playerId);
    test::FreeResearchSlot(station);
    test::FreeResearchSlot(station);
    test::Tick(star, 1);
    REQUIRE(artifact_trip::SlotsForTrips(star, playerId) == 1);
}

int Shipments(Object *holder) {
    int count = 0;
    for (Object *job : test::Jobs(objects::TradeJobs(holder))) count += objects::Artifact(job) ? 0 : 1;
    return count;
}

// Makes the transport's artifact a level 1 one: the strategic artifact (strategic_artifact).
void MakeStrategic(Object *transport) { ArtifactLevel.Write<int>(objects::Artifact(FirstArtifactJob(transport)), 0); }

std::unique_ptr<ShipmentDuty> NewDuty(Send send, bool untilNoneReady, bool fromHolders, bool drones = false) {
    return std::make_unique<ShipmentDuty>(std::move(send), false, untilNoneReady, fromHolders, drones);
}

struct Copy {
    test::Login login{};
    game::Handle handle;
    Object *star = nullptr;
    int64_t playerId = 0;
};

Copy CopyOf(const char *session) {
    auto login = test::Load(session);
    game::Handle handle(home_star::Copy(login.system));
    Object *star = handle.Get();
    return {login, std::move(handle), star, test::PlayerId(login.player)};
}

const utc::Time DropTime = *utc::ParseIso("2026-11-19T01:31:50Z");

// Scan 7's evening star with one transport docked at a planet still carrying its artifact, and a duty fetching from
// holders that has made its first trip check (nothing to fly then, with the station full) and is now between checks,
// its next trip check 5 minutes off. Drop lands the artifact on the planet, as another player's transport would.
struct Landing {
    Copy copy;
    Object *star = nullptr, *player = nullptr, *transport = nullptr, *planet = nullptr;
    std::vector<game::Handle> sent;
    std::unique_ptr<ShipmentDuty> duty;
    utc::Ticks now{};

    // Ticks the star and steps the duty, then after(), until until() holds or span has passed.
    void Run(utc::Ticks span, const std::function<bool()> &until, const std::function<void()> &after = {}) {
        utc::Ticks end = now + span;
        while (now < end && !until()) {
            test::Tick(star, 1);
            now += utc::Seconds(1.0 / test::TicksPerSecond);
            duty->Step(star, player, now);
            if (after) after();
        }
    }

    void Drop() {
        game::Handle unload = UnloadArtifact(transport, planet);
        REQUIRE(test::Sender(star, player)(unload.Get()));
    }
};

std::unique_ptr<Landing> BeforeALanding() {
    auto landing = std::make_unique<Landing>();
    landing->copy = CopyOf(test::Scan7Evening);
    landing->star = landing->copy.star;
    landing->player = landing->copy.login.player;
    std::tie(landing->transport, landing->planet) = Spot(landing->star, landing->player);
    Fly(landing->star, landing->player, landing->transport, landing->planet);
    landing->duty = NewDuty(test::Sender(landing->star, landing->player, &landing->sent), true, true);
    landing->duty->Begin(utc::Minutes(60));
    landing->Run(utc::Seconds(30), [] { return false; });
    REQUIRE(landing->sent.empty());
    return landing;
}

}  // namespace

// The strategic artifact is never researched: a transport carrying it stays away from the station, slot free or not.
TEST_CASE("ATransportCarryingTheStrategicArtifactNeverGoesToTheStation") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Fly(copy.star, copy.login.player, transport, planet);
    MakeStrategic(transport);
    FreeOneSlotForATrip(copy.star, copy.playerId);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(objects::DockedObjectId(transport) == objects::ObjectId(planet));
    CHECK(strategic_artifact::Aboard(transport));
    for (const auto &command : sent) {
        CHECK(!(game::IsA(command.Get(), WaypointCommand) &&
                WaypointFleet.Read<int>(command.Get()) == objects::ObjectId(transport)));
    }
    NoProblems(log);
}

// A level 1 artifact on a planet with no brake under way is gathered onto the block ship (the user's request of 20
// November 2026), never taken to the research station, though a slot is free there.
TEST_CASE("ALevelOneArtifactOnAPlanetIsGatheredOntoTheBlockShip") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    MakeStrategic(transport);
    Park(copy.star, copy.login.player, transport, planet);
    FreeOneSlotForATrip(copy.star, copy.playerId);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, true);
    CHECK(duty->WillFetch(copy.star, copy.login.player));
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(!HasArtifact(planet));
    Object *blockShip = strategic_artifact::Find(copy.star, copy.playerId).ship;
    REQUIRE(blockShip);
    CHECK(!strategic_artifact::AtResearchStation(copy.star, blockShip));
    CHECK(AnyOf(sent, LoadJob));
    CHECK(log.Contains("gathering 1 level 1 artifact onto transport " + std::to_string(objects::ObjectId(blockShip)) +
                       ", the block ship"));
    NoProblems(log);
}

// While a brake holds its transport (shipment_plan::reserved) the level 1 artifacts on planets are parked on purpose,
// and nothing gathers them.
TEST_CASE("ABrakesParkedArtifactIsLeftWhereItIs") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    MakeStrategic(transport);
    Park(copy.star, copy.login.player, transport, planet);
    FreeOneSlotForATrip(copy.star, copy.playerId);
    int id = objects::ObjectId(transport);
    shipment_plan::reserved::Add(id);
    struct Unreserve {
        int id;
        ~Unreserve() { shipment_plan::reserved::Remove(id); }
    } unreserve{id};
    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(HasArtifact(planet));
    CHECK(strategic_artifact::Find(copy.star, copy.playerId).holder == planet);
    CHECK(!AnyOf(sent, LoadJob));
    NoProblems(log);
}

// The technique the user asked to keep (17 November 2026): a planet holding an artifact makes no shipments, and its
// shipment timer then skips its roll of the counter. Over one shipment period the parked star rolls once less than the
// same star without the artifact moved.
TEST_CASE("AnArtifactOnAPlanetSkipsThatPlanetsCounterRoll") {
    auto copy = CopyOf(test::Scan7Evening);
    game::Handle baselineHandle(home_star::Copy(copy.login.system));
    Object *baseline = baselineHandle.Get();
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Park(copy.star, copy.login.player, transport, planet);
    while (test::CurrentSubtick(baseline) < test::CurrentSubtick(copy.star)) test::Tick(baseline, 1);
    CHECK(home_star::Counter(baseline) == home_star::Counter(copy.star));
    CHECK(!game::CallVirtual<bool>(planet, CanGenerateShipmentsNow));
    int made = Shipments(planet);

    double period = game::CallVirtual<int>(planet, GetShipmentGenerationPeriod, -1) + 60;
    test::Play(copy.star, period, [](double) {}, [] { return false; });
    test::Play(baseline, period, [](double) {}, [] { return false; });
    CHECK(home_star::Counter(copy.star) == home_star::Counter(baseline) - 1);
    CHECK(Shipments(planet) == made);
}

// As the scan job runs it: a transport carrying an artifact, docked at a planet, flies it to the station once a slot is
// free there.
TEST_CASE("ATransportCarryingAnArtifactTakesItToTheStationWhenASlotIsFree") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Fly(copy.star, copy.login.player, transport, planet);
    FreeOneSlotForATrip(copy.star, copy.playerId);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, false);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(objects::DockedObjectId(transport) == objects::ObjectId(artifact_trip::Station(copy.star, copy.playerId)));
    CHECK(artifact_trip::ArtifactsAboard(transport) == 0);
    CHECK(log.Contains("transport " + std::to_string(objects::ObjectId(transport)) +
                       " handed its artifact to the research station"));
    CHECK(!AnyOf(sent, LoadJob));
    NoProblems(log);
}

// As the mining job runs it: an artifact waiting on a planet is fetched and taken to the station's free slot, and the
// planet can make shipments again.
TEST_CASE("TheMiningJobFetchesAnArtifactFromAPlanetForAFreeSlot") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Park(copy.star, copy.login.player, transport, planet);
    FreeOneSlotForATrip(copy.star, copy.playerId);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(!HasArtifact(planet));
    CHECK(game::CallVirtual<bool>(planet, CanGenerateShipmentsNow));
    CHECK(AnyOf(sent, LoadJob));
    CHECK(log.Contains("artifact trip: 1 artifact to the research station"));
    CHECK(log.Contains("handed its artifact to the research station"));
    CHECK(artifact_trip::FreeSlots(artifact_trip::Station(copy.star, copy.playerId)) == 0);
    NoProblems(log);
}

// As the scan job runs it with --allow-planet-artifacts yes: an artifact on a planet stays there, slot free or not, so
// the planet's rolls stay as the scan's plan counted them.
TEST_CASE("AScanAllowingPlanetArtifactsLeavesAnArtifactOnAPlanet") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Park(copy.star, copy.login.player, transport, planet);
    FreeOneSlotForATrip(copy.star, copy.playerId);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, copy.login.player, &sent), true, false);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 10 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(HasArtifact(planet));
    CHECK(sent.empty());
    CHECK(log.Contains("leaving 1 artifact where it waits"));
}

// The user's rule for a full station: an artifact on a planet is fetched only when no shipment run flies (here the
// credit storage has no room for one), and its transport waits at the station for a slot.
TEST_CASE("AFullStationGetsAPlanetsArtifactWhenNoShipmentRunFlies") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Park(copy.star, copy.login.player, transport, planet);
    CHECK(artifact_trip::FreeSlots(artifact_trip::Station(copy.star, copy.playerId)) == 0);

    auto duty = NewDuty(test::Sender(copy.star, copy.login.player), true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(log.Contains("no shipment run: the credit storage"));
    CHECK(!HasArtifact(planet));
    CHECK(objects::DockedObjectId(transport) == objects::ObjectId(artifact_trip::Station(copy.star, copy.playerId)));
    CHECK(artifact_trip::ArtifactsAboard(transport) == 1);
    CHECK(log.Contains("transport " + std::to_string(objects::ObjectId(transport)) +
                       " waits at the research station with its artifact until a research slot is free"));
    NoProblems(log);
}

// The other half of that rule: with room for the credits and the hydrogen to fly, the run flies and the artifact stays
// on its planet. The shipments waiting are cut to one hold's worth, since a plan for all of them takes more memory than
// the test container has.
TEST_CASE("AFullStationLeavesAPlanetsArtifactWhenAShipmentRunFlies") {
    test::CapturedLog log;
    auto copy = CopyOf(test::Scan7Evening);
    auto [transport, planet] = Spot(copy.star, copy.login.player);
    Park(copy.star, copy.login.player, transport, planet);
    test::SetCredits(copy.login.player, 0);
    int keep = objects::TradeCapacity(transport).second;
    for (Object *holder : test::StaticObjects(copy.star)) {
        if (objects::Owner(holder) != copy.playerId) continue;
        game::Refs shipments;
        for (Object *job : test::Jobs(objects::TradeJobs(holder))) {
            if (!objects::Artifact(job)) shipments.push_back(job);
        }
        for (size_t i = keep; i < shipments.size(); i++) test::RemoveJob(objects::TradeJobs(holder), shipments[i]);
        keep = std::max(0, keep - (int)shipments.size());
    }
    CHECK(shipment_plan::Readiness(copy.star, copy.playerId).first);

    auto duty = NewDuty(test::Sender(copy.star, copy.login.player), false, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, copy.login.player, copy.star, 60 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(log.Contains("the shipment run is over"));
    CHECK(!log.Contains("artifact trip"));
    CHECK(HasArtifact(planet));
}

// The user's rule for scans: none starts while an artifact waits on a planet or moon that trips cannot take to the
// research station (here the station is full), unless allowed.
TEST_CASE("AScanDoesNotStartWhileAnArtifactTripsCannotTakeWaitsOnAPlanet") {
    auto copy = CopyOf(test::Scan7Evening);
    Object *player = copy.login.player;
    CHECK(!scan::ArtifactsBlockStart(copy.star, player, false, true));
    auto [transport, planet] = Spot(copy.star, player);
    Park(copy.star, player, transport, planet);
    auto blocked = scan::ArtifactsBlockStart(copy.star, player, false, true);
    REQUIRE(blocked);
    CHECK(blocked->rfind("1 artifact waits on " + ShipmentRun::Describe(copy.star, planet), 0) == 0);
    CHECK(blocked->find("Trips cannot take it to the research station: the research station has 0 slots free for 1.") !=
          std::string::npos);
    std::string end = "--allow-planet-artifacts yes";
    CHECK(blocked->size() >= end.size());
    CHECK(blocked->compare(blocked->size() - end.size(), end.size(), end) == 0);
    CHECK(!scan::ArtifactsBlockStart(copy.star, player, true, true));
}

// The user's rule of 18 November 2026: a scan waits while trips can take the artifacts on its planets and moons to the
// research station, here two Red Star 6 artifacts that only the saved Shipments loadout's hold takes, and stops when
// they cannot: without shipments, or without that loadout.
TEST_CASE("AScanWaitsForTripsThatCanTakeTheArtifactsWaiting") {
    auto copy = CopyOf(test::BigArtifacts);
    Object *player = copy.login.player;
    CHECK(artifact_trip::OnHolders(copy.star, copy.playerId).size() == 2);
    CHECK(!artifact_trip::WhyNotAllTaken(copy.star, player));
    CHECK(!scan::ArtifactsBlockStart(copy.star, player, false, true));
    auto off = scan::ArtifactsBlockStart(copy.star, player, false, false);
    REQUIRE(off);
    CHECK(off->find("Trips cannot take them to the research station: shipments are off, and trips fly with them.") !=
          std::string::npos);
    test::RemoveDesigns(player, [](Object *design) { return test::DesignName(design) == shipment_drone::ShipmentsLoadout; });
    CHECK(artifact_trip::WhyNotAllTaken(copy.star, player) ==
          "no transport's hold takes 5 slots, as fitted or in its saved Shipments loadout");
    CHECK(scan::ArtifactsBlockStart(copy.star, player, false, true));
}

// The user's request of 18 November 2026: with only the drone's transport free, whose Shipment Drone loadout holds 2,
// and two Red Star 6 artifacts of 5 slots each on a moon, the transport goes into the saved Shipments loadout, takes
// each artifact to the research station, and goes back into the Shipment Drone loadout once none waits. The credit
// storage is full, so no shipment run flies.
TEST_CASE("ATransportTooSmallForAnArtifactTakesTheShipmentsLoadoutForTheTrips") {
    test::CapturedLog log;
    auto copy = CopyOf(test::BigArtifacts);
    Object *player = copy.login.player;
    Object *transport = shipment_drone::Carrier(copy.star, copy.playerId);
    REQUIRE(transport);
    Object *drone = miner_loadout::Saved(player, transport, shipment_drone::Loadout);
    Object *shipments = miner_loadout::Saved(player, transport, shipment_drone::ShipmentsLoadout);
    CHECK(miner_loadout::Wears(transport, drone));
    CHECK(artifact_trip::SlotsForTrips(copy.star, copy.playerId) == 2);
    CHECK(artifact_trip::Plan(copy.star, copy.playerId, true, false).Routes.empty());
    CHECK(artifact_trip::HoldIn(transport, shipments, player) == 6);
    auto bigger = artifact_trip::BiggerHold(copy.star, player);
    CHECK((bigger && bigger->first == transport));
    test::SetCredits(player, test::MaxCredits(player));
    test::SetHydrogen(player, 1000);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, player, &sent), true, true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, player, copy.star, 30 * 60, [&] { return duty->Done(); });
    CHECK(duty->Done());
    CHECK(artifact_trip::OnHolders(copy.star, copy.playerId).empty());
    std::string id = std::to_string(objects::ObjectId(transport));
    CHECK(log.Contains("putting transport " + id + " in the " + shipment_drone::ShipmentsLoadout + " loadout"));
    CHECK(CountOf(log.Text(), "transport " + id + " handed its artifact to the research station") == 2);
    CHECK(log.Contains("putting transport " + id + " in the " + shipment_drone::Loadout + " loadout"));
    CHECK(miner_loadout::Wears(transport, drone));
    CHECK(std::count_if(sent.begin(), sent.end(), [](const game::Handle &c) { return game::IsA(c.Get(), ReplaceModules); }) == 2);
    NoProblems(log);
}

// The user's rule of 18 November 2026, while a scan runs too: an artifact that comes to a moon during the scan goes to
// the research station when a slot is free there, in the saved Shipments loadout when no empty transport's hold takes
// it, as the scan job's shipment duty runs it (artifacts fetched from holders unless --allow-planet-artifacts yes).
TEST_CASE("AnArtifactThatComesToAMoonDuringAScanGoesToTheResearchStation") {
    test::CapturedLog log;
    auto copy = CopyOf(test::ArtifactDuringScan);
    Object *player = copy.login.player;
    auto scanning = [&] {
        for (Object *item : test::StaticObjects(copy.star)) {
            if (!game::IsA(item, LogicSpaceBuilding)) continue;
            Object *component = test::Component(item, LogicSectorScannerComponent);
            if (component && TicksForScout.Read<int>(component) > 0) return true;
        }
        return false;
    };
    CHECK(scanning());
    auto waiting = artifact_trip::OnHolders(copy.star, copy.playerId);
    REQUIRE(waiting.size() == 1);
    auto [moon, artifact] = waiting[0];
    CHECK(!strategic_artifact::Is(artifact));
    CHECK(artifact_trip::SlotsForTrips(copy.star, copy.playerId) == 2);
    Object *transport = shipment_drone::Carrier(copy.star, copy.playerId);
    REQUIRE(transport);

    std::vector<game::Handle> sent;
    auto duty = NewDuty(test::Sender(copy.star, player, &sent), true, true, true);
    duty->Begin(utc::Ticks::zero());
    Drive(*duty, player, copy.star, 30 * 60,
          [&] { return artifact_trip::OnHolders(copy.star, copy.playerId).empty() && duty->Done(); });
    CHECK(artifact_trip::OnHolders(copy.star, copy.playerId).empty());
    CHECK(!HasArtifact(moon));
    std::string id = std::to_string(objects::ObjectId(transport));
    CHECK(log.Contains("putting transport " + id + " in the " + shipment_drone::ShipmentsLoadout + " loadout"));
    CHECK(log.Contains("transport " + id + " handed its artifact to the research station"));
    CHECK(scanning());
    NoProblems(log);
}

// The drone's transport keeps its loadout while its drone is out: no transport is put in the Shipments loadout then.
TEST_CASE("TheDronesTransportIsNotRefittedWhileItsDroneIsOut") {
    auto copy = CopyOf(test::BigArtifacts);
    Object *player = copy.login.player;
    Object *transport = shipment_drone::Carrier(copy.star, copy.playerId);
    REQUIRE(transport);
    test::SetHydrogen(player, 3000);
    Object *module = shipment_drone::Module(transport);
    test::Play(copy.star, 6 * 3600, [](double) {}, [&] { return ActivateCooldownTimer.Read<int>(module) <= 0; });
    Send send = test::Sender(copy.star, player);
    bool launched = false;
    for (Object *target : shipment_drone::Reach(copy.star, copy.playerId)) {
        game::Handle launch = shipment_drone::Launch(transport, target, player);
        if (launch && send(launch.Get())) {
            launched = true;
            break;
        }
    }
    REQUIRE(launched);
    test::Play(copy.star, 5, [](double) {}, [&] { return shipment_drone::Live(copy.star, copy.playerId) != nullptr; });
    CHECK(shipment_drone::Live(copy.star, copy.playerId));
    CHECK(!artifact_trip::BiggerHold(copy.star, player));
}

// The user's rule, the research station first: an artifact that lands on a planet between shipment checks is fetched
// at once, not at the next trip check 5 minutes on.
TEST_CASE("AnArtifactThatLandsBetweenChecksIsFetchedAtOnce") {
    test::CapturedLog log;
    auto landing = BeforeALanding();
    FreeOneSlotForATrip(landing->star, landing->copy.playerId);
    landing->Drop();
    utc::Ticks dropped = landing->now;
    landing->Run(utc::Minutes(4), [&] { return AnyOf(landing->sent, LoadJob); });
    CHECK(AnyOf(landing->sent, LoadJob));
    CHECK_MESSAGE(landing->now - dropped < utc::Minutes(1), "loaded after the drop");
    landing->Run(utc::Minutes(10), [&] { return !landing->duty->Flying(); });
    CHECK(!HasArtifact(landing->planet));
    CHECK(log.Contains("transport " + std::to_string(objects::ObjectId(landing->transport)) +
                       " handed its artifact to the research station"));
    NoProblems(log);
}

// The scan job's side: from the landing until the artifact is aboard it holds its plan (FetchHold), so nothing is
// planned or sent on a star whose planet has lost its rolls only until the trip comes; then it plans.
TEST_CASE("TheScanJobHoldsItsPlanUntilTheLandedArtifactIsAboard") {
    test::CapturedLog log;
    auto landing = BeforeALanding();
    scan::FetchHold hold;
    CHECK(!hold.Step(landing->star, landing->player, landing->duty.get(), DropTime));
    FreeOneSlotForATrip(landing->star, landing->copy.playerId);
    landing->Drop();
    bool heldWhileWaiting = true, waitedOnce = false, heldAfter = true;
    landing->Run(
        utc::Minutes(4), [&] { return waitedOnce && artifact_trip::ArtifactsAboard(landing->transport) > 0; },
        [&] {
            bool waiting = HasArtifact(landing->planet);
            bool holding = hold.Step(landing->star, landing->player, landing->duty.get(), DropTime + landing->now);
            waitedOnce |= waiting;
            heldWhileWaiting &= !waiting || holding;
            heldAfter = holding;
        });
    CHECK(waitedOnce);
    CHECK(heldWhileWaiting);
    CHECK(!heldAfter);
    CHECK(!HasArtifact(landing->planet));
    CHECK(log.Contains("a trip takes it to the research station first, and the plan waits until it is aboard"));
    CHECK(log.Contains("no artifact waits on the planets or moons now: planning"));
}

// With the research station full no trip can take the artifact, so the scan job does not wait for one.
TEST_CASE("TheScanJobDoesNotWaitWhenNoTripCanTakeTheArtifact") {
    test::CapturedLog log;
    auto landing = BeforeALanding();
    landing->Drop();
    landing->Run(utc::Seconds(1), [&] { return HasArtifact(landing->planet); });
    CHECK(HasArtifact(landing->planet));
    CHECK(!landing->duty->WillFetch(landing->star, landing->player));
    scan::FetchHold hold;
    CHECK(!hold.Step(landing->star, landing->player, landing->duty.get(), DropTime));
    CHECK(landing->sent.empty());
    CHECK(!log.Contains("the plan waits"));
}

// A trip that does not come (the duty is not stepped here, so it never flies the trip it has): the scan job waits
// FetchWait at most, then plans with the artifact where it is, and does not wait for that artifact again.
TEST_CASE("TheScanJobWaitsAtMostFetchWaitForATrip") {
    test::CapturedLog log;
    auto landing = BeforeALanding();
    FreeOneSlotForATrip(landing->star, landing->copy.playerId);
    landing->Drop();
    test::Tick(landing->star, 1);
    CHECK(HasArtifact(landing->planet));
    CHECK(landing->duty->WillFetch(landing->star, landing->player));
    scan::FetchHold hold;
    utc::Ticks wait = scan::FetchHold::FetchWait;
    ShipmentDuty *duty = landing->duty.get();
    CHECK(hold.Step(landing->star, landing->player, duty, DropTime));
    CHECK(hold.Step(landing->star, landing->player, duty, DropTime + wait - utc::Seconds(1)));
    CHECK(!hold.Step(landing->star, landing->player, duty, DropTime + wait));
    CHECK(log.Contains("is still there after 15 min: planning with it there"));
    CHECK(!hold.Step(landing->star, landing->player, duty, DropTime + wait + utc::Seconds(10)));
}

// The artifact gone before the trip loads it, as when the player who dropped it takes it back: the transport stands
// down where it is, with no problem logged, no load sent and no failed trip.
TEST_CASE("ATripStandsDownWhenItsArtifactIsGoneBeforeTheLoad") {
    test::CapturedLog log;
    auto landing = BeforeALanding();
    FreeOneSlotForATrip(landing->star, landing->copy.playerId);
    landing->Drop();
    bool taken = false;
    landing->Run(
        utc::Minutes(2), [&] { return taken && !landing->duty->Flying(); },
        [&] {
            if (!taken && landing->duty->Flying()) {
                // Off the planet as another player's load would take it.
                test::RemoveJobs(objects::TradeJobs(landing->planet),
                                 [](Object *job) { return objects::IsArtifactButNotRelic(job); });
                taken = true;
            }
        });
    CHECK(taken);
    CHECK(!landing->duty->Flying());
    CHECK(!AnyOf(landing->sent, LoadJob));
    CHECK(log.Contains("transport 1 stands down at " + ShipmentRun::Describe(landing->star, landing->planet)));
    CHECK(log.Contains("transport " + std::to_string(objects::ObjectId(landing->transport)) +
                       " stood down: the artifact it went for had gone"));
    CHECK(objects::DockedObjectId(landing->transport) == objects::ObjectId(landing->planet));
    CHECK(!log.Contains("handed its artifact"));
    CHECK(!log.Contains("PROBLEM:"));
    // The one LOCAL line is the run noticing its pickup gone, which is what stands it down.
    CHECK(CountOf(log.Text(), "LOCAL:") == 1);
    CHECK(log.Contains("LOCAL: 1 of the shipments planned at"));
}

// The race of 19 November 2026 at 15:07 NZ: transport 250, the only transport free to fetch, holds shipments (left
// aboard by a refused load) while artifacts wait. The trip still comes first: 250 unloads its shipments where it is
// docked, takes the Shipments loadout and fetches the artifacts, and the scan job's wait sees a trip coming throughout.
TEST_CASE("ATransportHoldingShipmentsUnloadsThemToFetchAnArtifact") {
    test::CapturedLog log;
    auto copy = CopyOf(test::BigArtifacts);
    Object *star = copy.star, *player = copy.login.player;
    test::SetHydrogen(player, 1000);
    test::SetCredits(player, test::MaxCredits(player));
    Object *transport = shipment_drone::Carrier(star, copy.playerId);
    REQUIRE(transport);
    Object *holder = nullptr;
    for (Object *item : test::StaticObjects(star)) {
        if (artifact_trip::IsHolder(item, copy.playerId) && Shipments(item) >= 2 && Leg(star, player, transport, item)) {
            holder = item;
            break;
        }
    }
    REQUIRE(holder);
    Fly(star, player, transport, holder);
    std::vector<int> two;
    for (Object *job : test::Jobs(objects::TradeJobs(holder))) {
        if (!objects::Artifact(job) && two.size() < 2) two.push_back(objects::ShipmentUid(job));
    }
    game::Handle load = JobCommand(LoadJob, NewLoad, LoadUids, transport, holder, two);
    REQUIRE(test::Sender(star, player)(load.Get()));
    test::Tick(star, 1);
    CHECK(test::Jobs(objects::CarriedJobs(transport)).size() == 2);
    CHECK(artifact_trip::Plan(star, copy.playerId, true, false).Routes.empty());
    CHECK(!artifact_trip::BiggerHold(star, player));

    auto duty = NewDuty(test::Sender(star, player), true, true, true);
    CHECK(duty->WillFetch(star, player));
    scan::FetchHold hold;
    bool heldThroughout = true;
    auto giveUp = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    utc::Ticks now{};
    duty->Begin(utc::Ticks::zero());
    while (now < utc::Minutes(30) && std::chrono::steady_clock::now() < giveUp &&
           !(artifact_trip::OnHolders(star, copy.playerId).empty() && duty->Done())) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty->Step(star, player, now);
        heldThroughout &= artifact_trip::OnHolders(star, copy.playerId).empty() ||
                          hold.Step(star, player, duty.get(), DropTime + now);
    }
    CHECK(artifact_trip::OnHolders(star, copy.playerId).empty());
    CHECK(heldThroughout);
    std::string id = std::to_string(objects::ObjectId(transport));
    CHECK(log.Contains("transport " + id + " carries shipments: unloading"));
    CHECK(log.Contains("putting transport " + id + " in the " + shipment_drone::ShipmentsLoadout + " loadout"));
    CHECK(CountOf(log.Text(), "transport " + id + " handed its artifact to the research station") == 2);
    NoProblems(log);
}

// The other half of that race: an artifact landing while a shipment run is being planned, after a trip in the
// Shipments loadout and the Shipment Drone loadout back on. The plan is dropped and the artifact fetched first (the
// Shipments loadout again, then the trip); the run is planned again after.
TEST_CASE("AnArtifactLandingWhileARunIsPlannedIsFetchedBeforeTheRun") {
    test::CapturedLog log;
    auto copy = CopyOf(test::BigArtifacts);
    Object *star = copy.star, *player = copy.login.player;
    test::SetHydrogen(player, 1000);
    Object *transport = shipment_drone::Carrier(star, copy.playerId);
    REQUIRE(transport);
    auto waiting = artifact_trip::OnHolders(star, copy.playerId);
    REQUIRE(!waiting.empty());
    auto last = *std::max_element(waiting.begin(), waiting.end(), [](const auto &a, const auto &b) {
        return objects::ShipmentUid(a.second) < objects::ShipmentUid(b.second);
    });
    Object *moon = last.first;
    game::Handle second(last.second);
    // Held back to land later, as another player's transport would drop it.
    test::RemoveJob(objects::TradeJobs(moon), second.Get());

    auto duty = NewDuty(test::Sender(star, player), true, true, true);
    size_t seen = 0;
    long landedAt = -1;
    auto giveUp = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    utc::Ticks now{};
    duty->Begin(utc::Ticks::zero());
    while (now < utc::Minutes(30) && std::chrono::steady_clock::now() < giveUp &&
           !(landedAt >= 0 && artifact_trip::OnHolders(star, copy.playerId).empty() && duty->Done())) {
        test::Tick(star, 1);
        now += utc::Seconds(1.0 / test::TicksPerSecond);
        duty->Step(star, player, now);
        if (landedAt < 0) {
            std::string text = log.Text();
            if (text.size() > seen) {
                bool planning = text.find("planning the shipment run", seen) != std::string::npos;
                seen = text.size();
                if (planning) {
                    test::AddJob(objects::TradeJobs(moon), second.Get());
                    landedAt = (long)text.size();
                }
            }
        }
    }
    REQUIRE_MESSAGE(landedAt >= 0, "no shipment run was planned");
    CHECK(artifact_trip::OnHolders(star, copy.playerId).empty());
    std::string after = log.Text().substr(landedAt);
    CHECK(after.find("an artifact landed while the shipment run was planned: the trip comes first") != std::string::npos);
    size_t fetched = after.find("transport " + std::to_string(objects::ObjectId(transport)) +
                                " handed its artifact to the research station");
    CHECK_MESSAGE(fetched != std::string::npos, after);
    size_t planned = after.find("shipment plan:");
    CHECK_MESSAGE((planned == std::string::npos || planned > fetched), after);
    NoProblems(log);
}

// The strategic artifact taken into the research station on 20 November 2026, waiting in a slot for its turn: found
// there, not missing, so the dashboard's alert says it is at the station while it can still be taken back out.
TEST_CASE("AStrategicArtifactInAResearchSlotIsFoundAtTheStation") {
    auto login = test::Load(test::StrategicInStation);
    int64_t playerId = test::PlayerId(login.player);
    auto place = strategic_artifact::Find(login.system, playerId);
    CHECK(!place.Missing());
    CHECK(!place.ship);
    CHECK(!place.holder);
    CHECK(place.station == artifact_trip::Station(login.system, playerId));
}
