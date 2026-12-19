#include "shipment_duty.hpp"

#include "artifact_brake.hpp"
#include "artifact_trip.hpp"
#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "log.hpp"
#include "pace.hpp"
#include "rules.hpp"
#include "shipment_drone.hpp"

#include <algorithm>
#include <map>

// The shipment drone's launch (ShipmentDuty, shipment_duty.hpp): the lanes it needs linked, its transport moved into
// reach, the launch sent and seen.
namespace hades::pilot {

namespace {

using namespace objects;
using game::Object;
namespace drone = shipment_drone;

constexpr utc::Ticks LinkWait = utc::Seconds(30);

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::MethodName GetStoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::ClassName LinkHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};
const game::MethodName NewLinkHubs{LinkHubs, ".ctor", 2};
const game::MethodName LinkFuelCost{LinkHubs, "GetFuelCost", 2};
const game::FieldName ErrorTid{names::LogicCommand, "ErrorTID"};
const game::FieldName AIHandler{LogicCapitalShip, "AIHandler"};
const game::ClassName DroneAIHandler{"Logic", "Logic", "LogicShipmentDroneAIHandler"};
const game::FieldName HydrogenOnBoard{DroneAIHandler, "m_hydroOnBoard"};

int64_t PlayerId(Object *player) { return game::Run<int64_t>(GetPlayerId, player); }
int StoredHydrogen(Object *player) { return game::Run<int>(StoredFuelInt, Economy(player)); }

utc::Ticks Pause() { return pace::HumanPause(pace::BeforeOrder); }

int Hydrogen(int64_t fuelFP3) { return (int)((fuelFP3 + FuelFPUnit() - 1) / FuelFPUnit()); }
int Hydrogen(const shipment_plan::Result &plan) { return Hydrogen(plan.FuelFP3); }

std::string S(int count) { return count == 1 ? "" : "s"; }

std::string Joined(const std::vector<std::string> &parts, const std::string &between) {
    std::string text;
    for (size_t i = 0; i < parts.size(); i++) text += (i ? between : "") + parts[i];
    return text;
}

bool SendCommand(const ShipmentDuty::Send &send, game::Handle &command) { return send(command.Get()); }

}  // namespace

// How this check's run treats the drone: its reach and work left to it, and staging for it while the hydrogen stored
// covers a launch; none with no drone transport or no launch coming.
std::optional<shipment_plan::DroneStaging> ShipmentDuty::DroneStaging(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    Object *carrier = drones_ ? drone::Carrier(system, playerId) : nullptr;
    if (!carrier) return std::nullopt;
    game::Refs reach = drone::Reach(system, playerId);
    if (reach.size() < 2) return std::nullopt;
    shipment_plan::DroneStaging staging;
    for (Object *item : reach) staging.Reach.insert(ObjectId(item));
    staging.Layout = Layout;
    staging.Hold = std::max(1, drone::Hold(system, carrier));
    if (drone::Live(system, playerId)) return staging;
    if (StoredHydrogen(player) - HydrogenReserve < drone::LaunchHydrogen(system, carrier)) return std::nullopt;
    staging.Stage = true;
    return staging;
}

// Launches the drone when a holder in its reach is about to fill, the hydrogen is spare and the payout fits, linking
// first the lanes its work needs (shipment_drone::LinksFor) and moving its transport into the reach; whether it
// started any of them.
bool ShipmentDuty::StartDrone(Object *system, Object *player, utc::Ticks now) {
    int64_t playerId = PlayerId(player);
    Object *carrier = drones_ ? drone::Carrier(system, playerId) : nullptr;
    if (!carrier || drone::Live(system, playerId)) return false;
    game::Refs reach = drone::Reach(system, playerId);
    drone::Work work = drone::WorkIn(reach);
    Object *filling = work.empty() ? nullptr : drone::AboutToFill(system, reach);
    if (!filling) return false;
    // The holder with the most work, the lowest object ID on a tie.
    std::vector<std::pair<game::Ref, int>> groups;
    for (auto &[holder, job] : work) {
        auto found = std::find_if(groups.begin(), groups.end(), [&](auto &group) { return group.first == holder; });
        if (found == groups.end()) {
            groups.push_back({holder, 1});
        } else {
            found->second++;
        }
    }
    std::stable_sort(groups.begin(), groups.end(), [](auto &a, auto &b) {
        if (a.second != b.second) return a.second > b.second;
        return ObjectId(a.first) < ObjectId(b.first);
    });
    Object *target = groups[0].first;
    std::vector<Hubs> links = drone::LinksFor(system, playerId, drone::SectorOf(system, target), work);
    int linkFuel = warp_lanes::Cost(links);
    std::string linking;
    if (!links.empty()) {
        std::vector<std::string> lanes;
        for (const Hubs &pair : links) lanes.push_back(warp_lanes::Describe(system, pair));
        linking = " and " + std::to_string(linkFuel) + " more to link " + Joined(lanes, " and ");
    }
    Object *economy = Economy(player);
    int cost = drone::LaunchHydrogen(system, carrier);
    int spare = StoredHydrogen(player) - HydrogenReserve - unflownFuel_;
    game::Refs jobs;
    for (auto &[holder, job] : work) jobs.push_back(job);
    int payout = drone::Payout(carrier, player, jobs);
    int room = MaxBCStorage.Read<int>(economy) - game::Run<int>(GetStoredBC, economy) - creditsComing_;
    std::string why = std::to_string(work.size()) + " shipment" + S((int)work.size()) + " wait for the drone and " +
                      ShipmentRun::Describe(system, filling) + " would fill when its planet's shipments come in " +
                      std::to_string(drone::SecondsToFiring(drone::PlanetOf(system, filling)) / 60) + " min";
    if (spare < cost + linkFuel) {
        log::Line("not launching the shipment drone: " + why + ", but it takes " + std::to_string(cost) + " hydrogen" +
                  linking + " and " + std::to_string(std::max(spare, 0)) + " is spare");
        return false;
    }
    if (payout > room) {
        log::Line("not launching the shipment drone: " + why + ", but it would bring up to " + std::to_string(payout) +
                  " credits, and the credit storage has room for " + std::to_string(std::max(room, 0)));
        return false;
    }
    if (dryRun_) {
        log::Line("not launching the shipment drone (dry run): " + why);
        return false;
    }
    Object *travel = TravelComponent(carrier);
    auto *waypoints = Waypoints(carrier);
    if (DockedObjectId(carrier) < 0 || !travel || IsTravelling(travel) || IsPreparingToDepart(travel) ||
        (waypoints && waypoints->size > 0)) {
        log::Line("not launching the shipment drone: " + why + ", but its transport " +
                  std::to_string(ObjectId(carrier)) + " is flying");
        return false;
    }
    log::Line("launching the shipment drone: " + why + "; up to " + std::to_string(payout) + " credits for " +
              std::to_string(cost) + " hydrogen" + linking);
    launchTarget_ = ObjectId(target);
    launchPayout_ = payout;
    if (links.empty()) return MoveOrLaunch(system, player, now);
    // A move the launch will need once the lanes are linked is costed now, so no lane is linked for a launch that
    // cannot follow.
    game::Refs linked = drone::SectorsLinked(system, drone::SectorOf(system, target), playerId, nullptr);
    Object *dock = StaticObject(system, DockedObjectId(carrier));
    if (!(dock && std::find(linked.begin(), linked.end(), drone::SectorOf(system, dock)) != linked.end())) {
        shipment_plan::Result move = drone::MoveTo(system, playerId, carrier, target);
        int moveFuel = Hydrogen(move);
        if (move.Routes.empty() || StoredHydrogen(player) - linkFuel - moveFuel - HydrogenReserve < cost) {
            log::Line(move.Routes.empty() ? "not launching: transport " + std::to_string(ObjectId(carrier)) + " has " +
                                                move.Note + " to " + ShipmentRun::Describe(system, target)
                                          : "not launching: moving transport " + std::to_string(ObjectId(carrier)) +
                                                " into the drone's reach takes " + std::to_string(moveFuel) +
                                                " hydrogen, which would leave too little for the launch" + linking);
            return false;
        }
    }
    links_ = links;
    linkAt_ = now + Pause();
    linkSentAt_.reset();
    return true;
}

// The launch once the lanes its work needs are active: the drone's transport moved into the reach first when it is
// docked outside it; whether it started either.
bool ShipmentDuty::MoveOrLaunch(Object *system, Object *player, utc::Ticks now) {
    int64_t playerId = PlayerId(player);
    Object *carrier = drone::Carrier(system, playerId);
    Object *target = StaticObject(system, launchTarget_);
    if (!carrier || !target) {
        log::Line("LOCAL: the shipment drone's transport or its target is gone");
        return false;
    }
    int cost = drone::LaunchHydrogen(system, carrier);
    game::Refs sectors = drone::Sectors(system, drone::SectorOf(system, target));
    Object *dock = StaticObject(system, DockedObjectId(carrier));
    if (dock && std::find(sectors.begin(), sectors.end(), drone::SectorOf(system, dock)) != sectors.end()) {
        return SendLaunch(system, player, now);
    }
    shipment_plan::Result move = drone::MoveTo(system, playerId, carrier, target);
    int moveFuel = Hydrogen(move);
    if (move.Routes.empty() || StoredHydrogen(player) - moveFuel - HydrogenReserve < cost) {
        log::Line(move.Routes.empty() ? "not launching: transport " + std::to_string(ObjectId(carrier)) + " has " +
                                            move.Note + " to " + ShipmentRun::Describe(system, target)
                                      : "not launching: moving transport " + std::to_string(ObjectId(carrier)) +
                                            " into the drone's reach takes " + std::to_string(moveFuel) +
                                            " hydrogen, which would leave too little for the launch");
        return false;
    }
    log::Line("moving transport " + std::to_string(ObjectId(carrier)) + " into the drone's reach first, for " +
              std::to_string(moveFuel) + " hydrogen");
    moving_ = true;
    runCredits_ = 0;
    StartRun(std::move(move), now);
    return true;
}

// Links the launch's lanes one at a time, each after a pause and seen active before the next, then goes on to the
// launch. Only on stored hydrogen with HydrogenReserve kept, never crystals; a lane that cannot be linked drops the
// launch, so no hydrogen goes on a drone that cannot reach its work.
void ShipmentDuty::StepLinks(Object *system, Object *player, utc::Ticks now) {
    if (links_->empty()) {
        links_.reset();
        if (!MoveOrLaunch(system, player, now)) done_ = true;
        return;
    }
    int64_t playerId = PlayerId(player);
    auto [hub, other] = links_->front();
    std::string lane = warp_lanes::Describe(system, links_->front());
    if (linkSentAt_) {
        if (warp_lanes::IsActive(warp_lanes::Lane(hub))) {
            log::Line(lane + " is active");
            links_->erase(links_->begin());
            linkSentAt_.reset();
            linkAt_ = now + Pause();
        } else if (now - *linkSentAt_ > LinkWait) {
            log::Line("LOCAL: " + lane + " did not show active within " +
                      dotnet::Whole(std::chrono::duration<double>(LinkWait).count()) +
                      " s of linking it; not launching the shipment drone");
            links_.reset();
            linkSentAt_.reset();
            done_ = true;
        }
        return;
    }
    if (now < linkAt_) return;
    if (warp_lanes::IsActive(warp_lanes::Lane(hub))) {
        links_->erase(links_->begin());
        return;
    }
    int cost = game::RunStatic<int>(LinkFuelCost, hub, other);
    int stored = StoredHydrogen(player);
    bool again = warp_lanes::IsLapsedPair(playerId, hub, other);
    std::optional<std::string> refused;
    if (!again && !warp_lanes::IsLinkable(system, playerId, hub, other)) {
        refused = "its hubs are neither a lapsed lane still linked to each other nor the only two never linked";
    } else if (stored - HydrogenReserve < cost) {
        refused = "it takes " + std::to_string(cost) + " hydrogen, and " + std::to_string(stored) + " is stored with " +
                  std::to_string(HydrogenReserve) + " kept back";
    }
    if (refused) {
        log::Line("not linking " + lane + ": " + *refused + "; not launching the shipment drone");
        links_.reset();
        done_ = true;
        return;
    }
    log::Line("linking " + lane + (again ? " again" : " for the first time") + " for the shipment drone, for " +
              std::to_string(cost) + " hydrogen");
    game::Handle command(LinkHubs.Get().CreateNewInstance());
    game::Run<void>(NewLinkHubs, command.Get(), hub, other);
    if (!SendCommand(send_, command)) {
        log::Line("LOCAL: the client would not send the link; not launching the shipment drone");
        links_.reset();
        done_ = true;
        return;
    }
    linkSentAt_ = now;
}

bool ShipmentDuty::SendLaunch(Object *system, Object *player, utc::Ticks now) {
    int64_t playerId = PlayerId(player);
    Object *carrier = drone::Carrier(system, playerId);
    Object *target = StaticObject(system, launchTarget_);
    game::Handle launch = carrier && target ? drone::Launch(carrier, target, player) : game::Handle();
    shipsBeforeLaunch_.clear();
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) shipsBeforeLaunch_.insert(ObjectId(ship));
    if (!launch || !SendCommand(send_, launch)) {
        std::string reason = " (the drone's paired modules are not unlocked)";
        if (launch) {
            auto *error = ErrorTid.Read<game::String *>(launch.Get());
            reason = ": " + (error ? game::Text(error) : std::string());
        }
        log::Line("LOCAL: the client would not send the shipment drone's launch" + reason);
        return false;
    }
    launchSentAt_ = now;
    return true;
}

void ShipmentDuty::LaunchSeen(Object *system, Object *player, utc::Ticks now, utc::Ticks sent) {
    Object *live = drone::Live(system, PlayerId(player));
    if (live && !shipsBeforeLaunch_.count(ObjectId(live))) {
        Object *handler = AIHandler.Read<Object *>(live);
        std::string aboard =
            handler && game::IsA(handler, DroneAIHandler) ? std::to_string(HydrogenOnBoard.Read<int>(handler)) : "";
        log::Line("the shipment drone is out (" + aboard + " hydrogen aboard)");
        dronePayout_ = launchPayout_;
        launchSentAt_.reset();
        done_ = true;
        return;
    }
    if (now - sent > std::chrono::duration_cast<utc::Ticks>(drone::LaunchWait)) {
        log::Line("LOCAL: no shipment drone appeared within " +
                  dotnet::Format((double)drone::LaunchWait.count(), 15, true) + " s of the launch");
        launchSentAt_.reset();
        done_ = true;
    }
}

}  // namespace hades::pilot
