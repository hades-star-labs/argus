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

namespace hades::watcher {

namespace {

using namespace objects;
using game::Object;
namespace trip = artifact_trip;
namespace drone = shipment_drone;

constexpr int TripsPerCheck = 4;
constexpr utc::Ticks ArtifactCheckEvery = utc::Minutes(5);
// A loadout sent: nothing is planned or flown until the transport wears it, or LoadoutWait has passed.
constexpr utc::Ticks LoadoutWait = utc::Seconds(30);
constexpr utc::Ticks LinkWait = utc::Seconds(30);

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::MethodName SystemTick{names::LogicSolarSystem, "Tick", 0};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::MethodName GetStoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::MethodName NewReplaceModules{ReplaceModules, ".ctor", 2};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::MethodName NewUnloadJob{UnloadJob, ".ctor", 2};
const game::FieldName UnloadUids{UnloadJob, "m_jobUids"};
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

double PerHydrogen(const shipment_plan::Result &plan) {
    return plan.Routes.empty() ? 0 : plan.Credits / (double)std::max(1, Hydrogen(plan));
}

std::string S(int count) { return count == 1 ? "" : "s"; }

std::string Joined(const std::vector<std::string> &parts, const std::string &between) {
    std::string text;
    for (size_t i = 0; i < parts.size(); i++) text += (i ? between : "") + parts[i];
    return text;
}

int CarriedCount(Object *ship) {
    auto *jobs = CarriedJobs(ship);
    return jobs ? jobs->size : 0;
}

game::Refs Carried(Object *ship) {
    game::Refs jobs;
    auto *list = CarriedJobs(ship);
    for (int i = 0; list && i < list->size; i++) jobs.push_back(list->items->m_Items[i]);
    return jobs;
}

int LoadCount(const shipment_plan::Result &plan) {
    int count = 0;
    for (const auto &route : plan.Routes) {
        for (const auto &stop : route.Stops) count += (int)stop.Load.size();
    }
    return count;
}

bool AnyLoad(const shipment_plan::Result &plan) { return LoadCount(plan) > 0; }

bool SendCommand(const ShipmentDuty::Send &send, game::Handle &command) { return send(command.Get()); }

game::Handle NewReplace(Object *ship, Object *design) {
    game::Handle command(ReplaceModules.Get().CreateNewInstance());
    game::Run<void>(NewReplaceModules, command.Get(), ship, design);
    return command;
}

// The transport a run could fly in the player's saved Shipments loadout instead (the Cargo Bay Extension's bigger
// hold): one docked and still with an empty hold, that the game would refit now, not wearing that loadout and with a
// bigger hold in it, never the strategic artifact's, one the brake holds, nor the drone's while its drone is out.
std::optional<std::pair<game::Ref, game::Ref>> ShipmentsCandidate(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    Object *droneOut = drone::Live(system, playerId) ? drone::Carrier(system, playerId) : nullptr;
    game::Refs ships;
    for (Object *ship : trip::Transports(system, playerId)) {
        if (ship != droneOut && !strategic_artifact::Aboard(ship) && trip::Idle(ship) && CarriedCount(ship) == 0 &&
            miner_loadout::CanChange(ship)) {
            ships.push_back(ship);
        }
    }
    std::stable_sort(ships.begin(), ships.end(), [](Object *a, Object *b) { return ObjectId(a) < ObjectId(b); });
    for (Object *ship : ships) {
        Object *design = miner_loadout::Saved(player, ship, shipment_drone::ShipmentsLoadout);
        int hold = TradeCapacity(ship).second;
        if (design && !miner_loadout::Wears(ship, design) && trip::HoldIn(ship, design, player) > hold) {
            return std::pair{ship, design};
        }
    }
    return std::nullopt;
}

void LogRoutes(Object *system, const shipment_plan::Result &plan) {
    for (const auto &route : plan.Routes) {
        std::vector<std::string> stops;
        for (const auto &stop : route.Stops) {
            std::string text = ShipmentRun::Describe(system, plan.Nodes[stop.Node]);
            if (!stop.Unload.empty()) text += " (unload " + std::to_string(stop.Unload.size()) + ")";
            if (!stop.Load.empty()) text += " (load " + std::to_string(stop.Load.size()) + ")";
            stops.push_back(text);
        }
        log::Line("  transport " + std::to_string(route.TransportId) + ": " + Joined(stops, " > "));
    }
}

}  // namespace

ShipmentDuty::ShipmentDuty(Send send, bool dryRun, bool untilNoneReady, bool artifactsFromHolders, bool drones)
    : send_(std::move(send)), dryRun_(dryRun), untilNoneReady_(untilNoneReady),
      artifactsFromHolders_(artifactsFromHolders), drones_(drones) {}

ShipmentDuty::~ShipmentDuty() = default;

void ShipmentDuty::End() {
    if (Planning()) log::Line("the login ended while the shipment run was planned; the plan is stopped");
    DropPlan();
}

void ShipmentDuty::DropPlan() {
    if (planCancel_) planCancel_->store(1);
    planCancel_.reset();
    planning_.reset();
}

bool ShipmentDuty::Flying() const { return (run_ && !run_->Done()) || launchSentAt_ || links_; }

bool ShipmentDuty::Busy() const {
    return (!done_ && lastNow_ >= actAt_) || Flying() || planning_ || loadoutSent_;
}

int ShipmentDuty::CreditsOnTheWay() const { return (run_ && !run_->Done() ? runCredits_ : 0) + dronePayout_; }

void ShipmentDuty::Begin(utc::Ticks at) {
    actAt_ = at;
    DropPlan();
    run_.reset();
    runs_ = 0;
    trips_ = 0;
    tripTransports_.reset();
    tripBetweenChecks_ = false;
    moreWaiting_ = false;
    finishing_ = false;
    drone_.reset();
    replanned_ = false;
    unflownFuel_ = 0;
    moving_ = false;
    launchSentAt_.reset();
    links_.reset();
    linkSentAt_.reset();
    droneFitSent_ = false;
    holdFitSent_ = false;
    runFit_.reset();
    flyAfterFit_.reset();
    flyAfterFitTask_.reset();
    freeSent_ = false;
    done_ = false;
}

void ShipmentDuty::Finish() {
    finishing_ = true;
    if (!Flying()) done_ = true;
}

void ShipmentDuty::StartRun(shipment_plan::Result plan, utc::Ticks now) {
    run_ = std::make_unique<ShipmentRun>(std::move(plan), send_, [] { return Pause(); },
                                         [](const std::string &line) { log::Line(line); }, now);
}

void ShipmentDuty::Fly(shipment_plan::Result plan, utc::Ticks now) {
    runs_++;
    runCredits_ = plan.Credits;
    moreWaiting_ = plan.LeftForLater > 0;
    StartRun(std::move(plan), now);
}

void ShipmentDuty::Step(Object *system, Object *player, utc::Ticks now, int creditsComing) {
    lastNow_ = now;
    int64_t playerId = PlayerId(player);
    if (dronePayout_ > 0 && !drone::Live(system, playerId)) dronePayout_ = 0;
    NoteLandings(system, playerId, now);
    if (LoadoutPending(system, now)) return;
    if (flyAfterFit_) {
        shipment_plan::Result pending = std::move(*flyAfterFit_);
        auto keep = std::move(flyAfterFitTask_);
        flyAfterFit_.reset();
        int shipId = runFit_ ? runFit_->first : pending.Routes[0].TransportId;
        runFit_.reset();
        Object *ship = Ship(system, shipId);
        if (finishing_) {
            done_ = true;
        } else if (!ship ||
                   !miner_loadout::Wears(ship, miner_loadout::Saved(player, ship, shipment_drone::ShipmentsLoadout))) {
            NoRun(system, player, now,
                  "not flying the shipment run: transport " + std::to_string(shipId) + " does not wear the " +
                      shipment_drone::ShipmentsLoadout + " loadout");
        } else {
            Fly(std::move(pending), now);
        }
        return;
    }
    if ((checkAsked_ || tripAsked_) && !run_ && !planning_ && !launchSentAt_ && !links_ && !finishing_) {
        bool asked = tripAsked_;
        checkAsked_ = false;
        tripAsked_ = false;
        if (asked) {
            log::Line("an artifact trip was asked for");
            bool wasDone = done_;
            done_ = false;
            trips_ = 0;
            if (!StartTrip(system, player, now, false)) {
                log::Line("no artifact trip now: nothing aboard or waiting can reach a free research slot, or too little "
                          "hydrogen");
                done_ = wasDone;
            }
            return;
        }
        log::Line("a shipment check was asked for");
        Begin(now);
    }
    if (done_) return;
    creditsComing_ = creditsComing;
    if (links_) {
        StepLinks(system, player, now);
        return;
    }
    if (launchSentAt_) {
        LaunchSeen(system, player, now, *launchSentAt_);
        return;
    }
    if (run_) {
        run_->Step(system, now);
        if (!run_->Done()) return;
        if (tripTransports_) {
            TripOver(system, player, now);
            return;
        }
        if (gathering_) {
            gathering_ = false;
            run_.reset();
            log::Line("the gathering round is over");
            if (gatherBetweenChecks_) {
                done_ = finishing_;
                return;
            }
            actAt_ = now + Pause();
            return;
        }
        run_.reset();
        if (moving_) {
            moving_ = false;
            if (!SendLaunch(system, player, now)) done_ = true;
            return;
        }
        log::Line("the shipment run is over");
        if (!finishing_ && (untilNoneReady_ || (moreWaiting_ && runs_ < RunsPerVisit))) {
            log::Line(moreWaiting_ ? "planning another run for the shipments still waiting"
                                   : "checking for shipments made during the run");
            DropPlan();
            actAt_ = now + Pause();
            return;
        }
        EndCheck(system, player, now);
        return;
    }
    Object *economy = Economy(player);
    int maxStorage = MaxBCStorage.Read<int>(economy);
    int room = maxStorage - game::Run<int>(GetStoredBC, economy) - creditsComing;
    std::string roomNote = "the credit storage (" + std::to_string(maxStorage) + ") has room for " +
                           std::to_string(std::max(room, 0)) +
                           (creditsComing > 0 ? " with " + std::to_string(creditsComing) + " on the way" : "");
    if (!planning_) {
        if (now < actAt_) {
            // Between checks, an artifact trip flies on its own and the check keeps its time (the user's rule).
            if (now >= tripCheckAt_ && tripFailures_ < 2) {
                tripCheckAt_ = now + ArtifactCheckEvery;
                if (!StartTrip(system, player, now, false, true) && !StartGather(system, player, now, true) &&
                    (FitForArtifacts(system, player) || FreeForArtifacts(system, player))) {
                    tripCheckAt_ = now + Pause();
                }
            }
            return;
        }
        if (StartTrip(system, player, now, false) || StartGather(system, player, now, false)) return;
        if (FitForArtifacts(system, player) || FreeForArtifacts(system, player)) {
            actAt_ = now + Pause();
            return;
        }
        // The artifact comes first (the user's rule): no run and no Shipment Drone loadout takes the transport a trip
        // needs; the trip checks between checks keep trying.
        if (artifactsFromHolders_ && trip::OneCanBeTaken(system, player)) {
            NoRun(system, player, now,
                  "no shipment run: an artifact waits for a trip to the research station, which comes first");
            return;
        }
        if (EquipDrone(system, player)) return;
        drone_ = DroneStaging(system, player);
        replanned_ = false;
        unflownFuel_ = 0;
        // Only when the shipments waiting fill the hold or a holder is full (the user's rule).
        auto [fly, wait] = shipment_plan::Readiness(system, playerId, drone_ ? &*drone_ : nullptr);
        if (!fly) {
            NoRun(system, player, now, "no shipment run: " + wait.value_or(""));
            return;
        }
        if (room <= 0) {
            NoRun(system, player, now, "no shipment run: " + roomNote);
            return;
        }
        log::Line("planning the shipment run: " + *fly +
                  (drone_ && drone_->Stage ? "; staging shipments for the drone" : ""));
        planning_ = PlanRun(system, player, drone_);
        return;
    }
    if (!planning_->Completed()) return;
    // An artifact that landed while the run was planned: the plan is dropped, and the check starts again with the
    // trip.
    if (artifactsFromHolders_ && trip::OneCanBeTaken(system, player)) {
        log::Line("an artifact landed while the shipment run was planned: the trip comes first");
        DropPlan();
        actAt_ = now + Pause();
        return;
    }
    std::shared_ptr<plan_background::Task> planning = std::move(planning_);
    planning_.reset();
    if (planning->Faulted()) {
        log::Line("LOCAL: the shipment plan failed: " + planning->Error);
        done_ = true;
        return;
    }
    if (planning->Canceled()) throw std::runtime_error("A task was canceled.");
    runFit_ = planning->Refit;
    const shipment_plan::Result &plan = planning->Result;
    int fuel = Hydrogen(plan);
    if (plan.Routes.empty()) {
        log::Line("no shipment run: " + plan.Note);
    } else {
        log::Line("shipment plan: " + std::to_string(plan.Shipments.size()) + " shipments, " +
                  std::to_string(plan.Delivered) + " delivered for " + std::to_string(plan.Credits) + " credits, " +
                  std::to_string(plan.Staged) + " left nearer their destination" +
                  (plan.DroneStaged > 0 ? ", " + std::to_string(plan.DroneStaged) + " staged for the drone" : "") +
                  (plan.DroneRegrouped > 0 ? ", " + std::to_string(plan.DroneRegrouped) + " moved into the drone's groups"
                                           : "") +
                  "; " + std::to_string(fuel) + " hydrogen, " + std::to_string(plan.Routes.size()) + " transport" +
                  S((int)plan.Routes.size()) +
                  (plan.LeftForLater > 0 ? "; " + std::to_string(plan.LeftForLater) + " wait for the next run" : ""));
    }
    LogRoutes(system, plan);
    if (plan.DroneStaged + plan.DroneRegrouped > 0 && !replanned_ &&
        StoredHydrogen(player) - fuel - HydrogenReserve <
            drone::LaunchHydrogen(system, drone::Carrier(system, playerId))) {
        log::Line("the hydrogen left after this run would not cover a drone launch; planning again without staging");
        drone_.reset();
        replanned_ = true;
        planning_ = PlanRun(system, player, std::nullopt);
        return;
    }
    if (plan.Routes.empty()) {
        NoRun(system, player, now, std::nullopt);
    } else if (plan.Credits > room) {
        unflownFuel_ = fuel;
        NoRun(system, player, now,
              "not flying the shipment run: it would bring " + std::to_string(plan.Credits) + " credits, and " +
                  roomNote);
    } else if (StoredHydrogen(player) < fuel + HydrogenReserve) {
        unflownFuel_ = fuel;
        NoRun(system, player, now,
              "not flying the shipment run: it needs " + std::to_string(fuel) + " hydrogen and " +
                  std::to_string(StoredHydrogen(player)) + " is stored, keeping " + std::to_string(HydrogenReserve));
    } else if (dryRun_) {
        log::Line("not flying the shipment run (dry run)");
        done_ = true;
    } else if (finishing_) {
        done_ = true;
    } else if (runFit_) {
        // The run planned in the Shipments loadout: the loadout goes on first, and the run flies once it is worn.
        auto [shipId, design] = *runFit_;
        Object *ship = Ship(system, shipId);
        if (!ship || !trip::Idle(ship) || CarriedCount(ship) > 0 || !miner_loadout::CanChange(ship)) {
            runFit_.reset();
            NoRun(system, player, now,
                  "not flying the shipment run: transport " + std::to_string(shipId) +
                      " is no longer docked and empty to go into the " + shipment_drone::ShipmentsLoadout + " loadout");
            return;
        }
        log::Line("putting transport " + std::to_string(shipId) + " in the " + shipment_drone::ShipmentsLoadout +
                  " loadout for this run");
        game::Handle command = NewReplace(ship, design->Get());
        if (!SendCommand(send_, command)) {
            runFit_.reset();
            log::Line("LOCAL: the client would not send the loadout");
            done_ = true;
            return;
        }
        loadoutSent_ = LoadoutSent{shipId, design, lastNow_};
        flyAfterFit_ = plan;
        flyAfterFitTask_ = planning;
    } else {
        Fly(plan, now);
    }
}

// The run planned on a copy of the star as the transports are fitted and, with a transport that could go into the
// Shipments loadout (ShipmentsCandidate), again on a copy where it wears that loadout (the refit sent to the copy as
// the server would take it, so the plan counts the loadout's hold, Rush, and the hydrogen its modules add). The
// Shipments plan is chosen only when it earns more credits per hydrogen (the user's request of 24 November 2026:
// "only use cbe when there's enough shipments to warrant its use, otherwise just run 2"), and the task's Refit then
// says which transport to refit before it flies.
std::shared_ptr<plan_background::Task> ShipmentDuty::PlanRun(Object *system, Object *player,
                                                            const std::optional<shipment_plan::DroneStaging> &drone) {
    runFit_.reset();
    if (planCancel_) planCancel_->store(1);
    planCancel_ = std::make_shared<std::atomic<int>>(0);
    planCancelNumber_++;
    std::shared_ptr<std::atomic<int>> cancel = planCancel_;
    int64_t playerId = PlayerId(player);
    auto fitted = std::make_shared<game::Handle>(home_star::Copy(system));
    auto candidate = ShipmentsCandidate(system, player);
    if (!candidate) return plan_background::PlanInBackground(fitted->Get(), playerId, drone, cancel);
    auto [ship, design] = *candidate;
    int shipId = ObjectId(ship);
    auto refitted = std::make_shared<game::Handle>(home_star::Copy(system));
    Object *copied = Ship(refitted->Get(), shipId);
    bool refitSent = false;
    if (copied) {
        game::Handle command = NewReplace(copied, design);
        refitSent = home_star::CopySender(refitted->Get(), player)(command.Get());
    }
    if (!refitSent) return plan_background::PlanInBackground(fitted->Get(), playerId, drone, cancel);
    game::Run<void>(SystemTick, refitted->Get());
    if (!miner_loadout::Wears(copied, design)) {
        log::Line("LOCAL: the copy of the star did not put transport " + std::to_string(shipId) + " in the " +
                  shipment_drone::ShipmentsLoadout + " loadout; planning the run as fitted only");
        return plan_background::PlanInBackground(fitted->Get(), playerId, drone, cancel);
    }
    auto loadout = std::make_shared<game::Handle>(design);
    return plan_background::Start(
        {fitted, refitted, loadout}, cancel, [fitted, refitted, loadout, playerId, drone, shipId, cancel](auto &task) {
            const shipment_plan::DroneStaging *staging = drone ? &*drone : nullptr;
            shipment_plan::Result asFitted =
                plan_background::PlanWithRetries(fitted->Get(), playerId, staging, cancel.get());
            shipment_plan::Result shipments =
                plan_background::PlanWithRetries(refitted->Get(), playerId, staging, cancel.get());
            double fittedRate = PerHydrogen(asFitted), shipmentsRate = PerHydrogen(shipments);
            bool refit = !shipments.Routes.empty() && shipmentsRate > fittedRate;
            log::Line(std::string("the run in the ") + shipment_drone::ShipmentsLoadout + " loadout: " +
                      std::to_string(shipments.Shipments.size()) + " shipments, " +
                      std::to_string(shipments.Credits) + " credits for " + std::to_string(Hydrogen(shipments)) +
                      " hydrogen (" + dotnet::Format(shipmentsRate, 2, false) + " a hydrogen), as fitted " +
                      std::to_string(asFitted.Shipments.size()) + " shipments, " + std::to_string(asFitted.Credits) +
                      " credits for " + std::to_string(Hydrogen(asFitted)) + " hydrogen (" +
                      dotnet::Format(fittedRate, 2, false) + " a hydrogen): " +
                      (refit ? std::string("the ") + shipment_drone::ShipmentsLoadout + " loadout earns more"
                             : std::string("as fitted")));
            if (!refit) {
                task.Result = std::move(asFitted);
                return;
            }
            task.Refit = std::pair{shipId, loadout};
            task.Result = std::move(shipments);
        });
}

// The check ends with no run flown: while the station is full, an artifact on a holder is fetched now; otherwise the
// check ends.
void ShipmentDuty::NoRun(Object *system, Object *player, utc::Ticks now, const std::optional<std::string> &line) {
    if (line) log::Line(*line);
    if (!StartTrip(system, player, now, true)) EndCheck(system, player, now);
}

// The end of a check: the drone, then done.
void ShipmentDuty::EndCheck(Object *system, Object *player, utc::Ticks now) {
    if (!finishing_ && StartDrone(system, player, now)) return;
    done_ = true;
}

// With drones on and no transport carrying the Shipment Drone, one goes into the player's saved Shipment Drone
// loadout (the user's request of 18 November 2026), and the check waits for it: an idle transport with an empty hold,
// docked in the star's middle hex first, where the drone's reach covers the most holders, and never the strategic
// artifact's or one the brake holds. This also takes a transport back out of the Shipments loadout after a run flown
// in it. Not while an artifact waits on a holder for a trip that could fetch it now. True when the loadout was sent.
bool ShipmentDuty::EquipDrone(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    if (!drones_ || drone::Carrier(system, playerId) || droneFitSent_) return false;
    if (artifactsFromHolders_ && trip::OneCanBeTaken(system, player)) return false;
    struct Fit {
        game::Ref ship, design;
        int order;
    };
    std::vector<Fit> fits;
    for (Object *ship : trip::Transports(system, playerId)) {
        if (strategic_artifact::Aboard(ship) || !trip::Idle(ship) || CarriedCount(ship) != 0 ||
            !miner_loadout::CanChange(ship)) {
            continue;
        }
        Object *design = miner_loadout::Saved(player, ship, shipment_drone::Loadout);
        if (!design) continue;
        fits.push_back({ship, design, HexAt(system, Position(ship)) == 1 ? 0 : 1});
    }
    std::stable_sort(fits.begin(), fits.end(), [](const Fit &a, const Fit &b) { return a.order < b.order; });
    if (fits.empty()) return false;
    Object *transport = fits[0].ship, *design = fits[0].design;
    droneFitSent_ = true;
    if (dryRun_) {
        log::Line("would put transport " + std::to_string(ObjectId(transport)) + " in the " + shipment_drone::Loadout +
                  " loadout for the drone (dry run)");
        return false;
    }
    log::Line("no transport carries the Shipment Drone: putting transport " + std::to_string(ObjectId(transport)) +
              " in the " + shipment_drone::Loadout + " loadout");
    game::Handle command = NewReplace(transport, design);
    if (!SendCommand(send_, command)) {
        log::Line("LOCAL: the client would not send the loadout");
        return false;
    }
    loadoutSent_ = LoadoutSent{ObjectId(transport), std::make_shared<game::Handle>(design), lastNow_};
    return true;
}

// With artifacts to fetch from holders that no empty transport's hold takes, one goes into the player's saved
// Shipments loadout (artifact_trip::BiggerHold); the next trip planned takes it. True when the loadout was sent.
bool ShipmentDuty::FitForArtifacts(Object *system, Object *player) {
    if (!artifactsFromHolders_ || holdFitSent_ || finishing_) return false;
    auto fit = trip::BiggerHold(system, player);
    if (!fit) return false;
    auto [transport, design] = *fit;
    holdFitSent_ = true;
    if (dryRun_) {
        log::Line("would put transport " + std::to_string(ObjectId(transport)) + " in the " +
                  shipment_drone::ShipmentsLoadout +
                  " loadout, for an artifact too big for any empty transport's hold (dry run)");
        return false;
    }
    log::Line("no empty transport's hold takes the artifacts waiting: putting transport " +
              std::to_string(ObjectId(transport)) + " in the " + shipment_drone::ShipmentsLoadout + " loadout");
    game::Handle command = NewReplace(transport, design);
    if (!SendCommand(send_, command)) {
        log::Line("LOCAL: the client would not send the loadout");
        return false;
    }
    loadoutSent_ = LoadoutSent{ObjectId(transport), std::make_shared<game::Handle>(design), lastNow_};
    return true;
}

// With artifacts waiting that a trip could take but no idle empty transport can, even in the Shipments loadout, an
// idle transport carrying only shipments, whose hold then takes one, unloads them at the holder it is docked at when
// that holder has room, so it can fetch; the shipments wait there for a later run. True when the unload was sent.
bool ShipmentDuty::FreeForArtifacts(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    if (!artifactsFromHolders_ || freeSent_ || finishing_ || !trip::OneCanBeTaken(system, player) ||
        trip::BiggerHold(system, player) || AnyLoad(trip::Plan(system, playerId, true, false))) {
        return false;
    }
    std::optional<int> smallest;
    for (auto &[holder, artifact] : trip::OnHolders(system, playerId)) {
        if (strategic_artifact::Is(artifact)) continue;
        int slots = SlotsUsed(artifact);
        smallest = smallest ? std::min(*smallest, slots) : slots;
    }
    if (!smallest) throw std::invalid_argument("Sequence contains no elements");
    game::Refs ships = trip::Transports(system, playerId);
    std::stable_sort(ships.begin(), ships.end(), [](Object *a, Object *b) { return ObjectId(a) < ObjectId(b); });
    for (Object *ship : ships) {
        Object *dock = StaticObject(system, DockedObjectId(ship));
        game::Refs jobs = Carried(ship);
        int slots = 0;
        for (Object *job : jobs) slots += SlotsUsed(job);
        if (!trip::Idle(ship) || jobs.empty() || trip::ArtifactsAboard(ship) > 0 || strategic_artifact::Aboard(ship) ||
            trip::BestHold(ship, player) < *smallest || !trip::IsHolder(dock, playerId) ||
            FreeOutpostCapacity(dock) < slots) {
            continue;
        }
        freeSent_ = true;
        std::vector<int> uids;
        std::vector<std::string> listed;
        for (Object *job : jobs) {
            uids.push_back(ShipmentUid(job));
            listed.push_back(std::to_string(ShipmentUid(job)));
        }
        std::string where = ShipmentRun::Describe(system, dock);
        if (dryRun_) {
            log::Line("would unload " + Joined(listed, ", ") + " from transport " + std::to_string(ObjectId(ship)) +
                      " at " + where + " to free it for an artifact (dry run)");
            return false;
        }
        log::Line("an artifact waits and transport " + std::to_string(ObjectId(ship)) + " carries shipments: unloading " +
                  Joined(listed, ", ") + " at " + where + " for a later run, to free it for the trip");
        game::Handle command(UnloadJob.Get().CreateNewInstance());
        game::Run<void>(NewUnloadJob, command.Get(), ship, dock);
        UnloadUids.Write<Object *>(command.Get(), NewIntList(uids));
        if (!SendCommand(send_, command)) {
            log::Line("LOCAL: the client would not send the unload");
            return false;
        }
        return true;
    }
    return false;
}

// A loadout sent is waited for until the transport wears it, or for LoadoutWait.
bool ShipmentDuty::LoadoutPending(Object *system, utc::Ticks now) {
    if (!loadoutSent_) return false;
    auto [shipId, design, sentAt] = *loadoutSent_;
    Object *ship = Ship(system, shipId);
    bool worn = ship && miner_loadout::Wears(ship, design->Get());
    if (!worn && now - sentAt < LoadoutWait) return true;
    if (!worn) {
        log::Line("LOCAL: transport " + std::to_string(shipId) + " does not wear the loadout sent " +
                  dotnet::Whole(std::chrono::duration<double>(LoadoutWait).count()) + " s ago; going on");
    }
    loadoutSent_.reset();
    return false;
}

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
            log::Line(move.Routes.empty()
                          ? "not launching: transport " + std::to_string(ObjectId(carrier)) + " has " + move.Note +
                                " to " + ShipmentRun::Describe(system, target)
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
        log::Line(move.Routes.empty()
                      ? "not launching: transport " + std::to_string(ObjectId(carrier)) + " has " + move.Note + " to " +
                            ShipmentRun::Describe(system, target)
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
        refused = "it takes " + std::to_string(cost) + " hydrogen, and " + std::to_string(stored) +
                  " is stored with " + std::to_string(HydrogenReserve) + " kept back";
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

// An artifact landing on a holder brings the trip check forward to now, with the failures before it forgotten.
void ShipmentDuty::NoteLandings(Object *system, int64_t playerId, utc::Ticks now) {
    if (!artifactsFromHolders_) return;
    std::set<int> waiting;
    for (auto &[holder, artifact] : trip::OnHolders(system, playerId)) {
        if (!strategic_artifact::Is(artifact) || shipment_plan::reserved::Count() == 0) {
            waiting.insert(ShipmentUid(artifact));
        }
    }
    if (waitingSeen_ && !std::includes(waitingSeen_->begin(), waitingSeen_->end(), waiting.begin(), waiting.end())) {
        tripCheckAt_ = now;
        tripFailures_ = 0;
        holdFitSent_ = false;
        freeSent_ = false;
    }
    waitingSeen_ = waiting;
}

// Whether an artifact other than the strategic one, waiting on a holder, is about to go to the research station: a
// trip is under way, or a trip can take it once a transport is free and fitted for it (artifact_trip::OneCanBeTaken),
// which the duty sees to before any run; with a trip it could fly now, when the hydrogen covers it. Not in a dry run,
// which flies nothing.
bool ShipmentDuty::WillFetch(Object *system, Object *player) {
    if (!artifactsFromHolders_ || finishing_ || dryRun_) return false;
    if ((tripTransports_ || gathering_) && run_ && !run_->Done()) return true;
    int64_t playerId = PlayerId(player);
    if (shipment_plan::reserved::Count() == 0) {
        shipment_plan::Result round = trip::Gather(system, player);
        if (!round.Routes.empty()) {
            std::optional<int> fuel = GatherHydrogen(system, player, round);
            return fuel && StoredHydrogen(player) >= *fuel + HydrogenReserve;
        }
    }
    bool waiting = false;
    for (auto &[holder, artifact] : trip::OnHolders(system, playerId)) waiting |= !strategic_artifact::Is(artifact);
    if (!waiting) return false;
    if (tripFailures_ >= 2 || !trip::OneCanBeTaken(system, player)) return false;
    shipment_plan::Result plan = trip::Plan(system, playerId, true, false);
    return !AnyLoad(plan) || StoredHydrogen(player) >= Hydrogen(plan) + HydrogenReserve;
}

std::optional<int> ShipmentDuty::GatherHydrogen(Object *system, Object *player, const shipment_plan::Result &round) {
    std::vector<std::string> routes;
    for (const auto &route : round.Routes) {
        std::vector<std::string> stops;
        for (const auto &stop : route.Stops) {
            std::vector<std::string> loads;
            for (int uid : stop.Load) loads.push_back(std::to_string(uid));
            stops.push_back(std::to_string(ObjectId(round.Nodes[stop.Node])) + "+" + Joined(loads, "+"));
        }
        routes.push_back(std::to_string(route.TransportId) + ":" + Joined(stops, ","));
    }
    std::string key = Joined(routes, ";");
    if (!gatherHydrogen_ || gatherHydrogen_->first != key) {
        game::Handle copy(home_star::Copy(system));
        std::optional<artifact_brake::Flight> flight = artifact_brake::Fly(copy.Get(), player, round);
        gatherHydrogen_ = {key, flight ? std::optional<int>(Hydrogen(flight->FuelFP3)) : std::nullopt};
    }
    return gatherHydrogen_->second;
}

// Gathers the level 1 artifacts waiting on holders onto the block ship (artifact_trip::Gather) when the hydrogen
// covers it; whether it did. betweenChecks: between shipment checks, which says nothing when none flies.
bool ShipmentDuty::StartGather(Object *system, Object *player, utc::Ticks now, bool betweenChecks) {
    if (!artifactsFromHolders_ || finishing_) return false;
    shipment_plan::Result round = trip::Gather(system, player);
    if (round.Routes.empty()) return false;
    std::optional<int> hydrogen = GatherHydrogen(system, player, round);
    if (!hydrogen) return false;
    int fuel = *hydrogen;
    int count = LoadCount(round);
    bool affordable = StoredHydrogen(player) >= fuel + HydrogenReserve;
    if (betweenChecks && (!affordable || dryRun_)) return false;
    log::Line("gathering " + std::to_string(count) + " level 1 artifact" + S(count) + " onto transport " +
              std::to_string(round.Routes[0].TransportId) + ", the block ship, for " + std::to_string(fuel) +
              " hydrogen");
    LogRoutes(system, round);
    if (!affordable || dryRun_) {
        log::Line(dryRun_ ? std::string("not gathering (dry run)")
                          : "not gathering: it needs " + std::to_string(fuel) + " hydrogen and " +
                                std::to_string(StoredHydrogen(player)) + " is stored, keeping " +
                                std::to_string(HydrogenReserve));
        return false;
    }
    runCredits_ = 0;
    DropPlan();
    gathering_ = true;
    gatherBetweenChecks_ = betweenChecks;
    StartRun(std::move(round), now);
    return true;
}

// Plans the artifact trips and flies them when the hydrogen covers them; whether it did. whenFull: only to fetch an
// artifact on a holder for a station with no slot free for it. betweenChecks: a trip between shipment checks, which
// says nothing when none flies.
bool ShipmentDuty::StartTrip(Object *system, Object *player, utc::Ticks now, bool whenFull, bool betweenChecks) {
    int64_t playerId = PlayerId(player);
    auto onHolders = trip::OnHolders(system, playerId);
    int waiting = (int)onHolders.size();
    if (!artifactsFromHolders_ && waiting > 0 && holdersNoted_ != waiting) {
        holdersNoted_ = waiting;
        std::vector<std::string> where;
        for (auto &[holder, artifact] : onHolders) where.push_back(ShipmentRun::Describe(system, holder));
        log::Line("leaving " + std::to_string(waiting) + " artifact" + S(waiting) + " where " +
                  (waiting == 1 ? "it waits" : "they wait") + " (" + Joined(where, ", ") +
                  "): a planet holding one skips its counter rolls");
    }
    if (finishing_ || (!betweenChecks && trips_ >= TripsPerCheck) ||
        (whenFull && (!artifactsFromHolders_ || waiting == 0 || trip::SlotsForTrips(system, playerId) > 0))) {
        return false;
    }
    shipment_plan::Result plan = trip::Plan(system, playerId, artifactsFromHolders_, whenFull);
    if (plan.Routes.empty()) return false;
    int fuel = Hydrogen(plan);
    int artifacts = 0;
    for (const auto &route : plan.Routes) {
        for (const auto &stop : route.Stops) artifacts += (int)stop.Load.size();
        artifacts += trip::ArtifactsAboard(Ship(system, route.TransportId));
    }
    bool affordable = StoredHydrogen(player) >= fuel + HydrogenReserve;
    if (betweenChecks && (!affordable || dryRun_)) return false;
    log::Line("artifact trip: " + std::to_string(artifacts) + " artifact" + S(artifacts) +
              " to the research station, " + std::to_string(fuel) + " hydrogen" +
              (whenFull ? ", fetched while no shipment run flies; the research station is full, so its transport waits "
                          "there for a free slot"
                        : ""));
    LogRoutes(system, plan);
    if (!affordable) {
        log::Line("not flying the artifact trip: it needs " + std::to_string(fuel) + " hydrogen and " +
                  std::to_string(StoredHydrogen(player)) + " is stored, keeping " + std::to_string(HydrogenReserve));
        return false;
    }
    if (dryRun_) {
        log::Line("not flying the artifact trip (dry run)");
        return false;
    }
    trips_ += betweenChecks ? 0 : 1;
    runCredits_ = 0;
    DropPlan();
    tripTransports_ = std::vector<int>{};
    for (const auto &route : plan.Routes) tripTransports_->push_back(route.TransportId);
    tripForFullStation_ = whenFull;
    tripBetweenChecks_ = betweenChecks;
    StartRun(std::move(plan), now);
    return true;
}

// Each transport is docked at the station; the artifacts it still holds wait for a slot, which is a problem only
// while the station has one free.
void ShipmentDuty::TripOver(Object *system, Object *player, utc::Ticks now) {
    Object *station = trip::Station(system, PlayerId(player));
    bool failed = false;
    for (int id : *tripTransports_) {
        Object *ship = Ship(system, id);
        int held = ship ? trip::ArtifactsAboard(ship) : 0;
        if (ship && run_->StoodDown().count(id)) {
            log::Line("transport " + std::to_string(id) + " stood down: the artifact it went for had gone");
            continue;
        }
        if (!ship || !station || DockedObjectId(ship) != ObjectId(station)) {
            failed = true;
            continue;
        }
        if (held == 0) {
            log::Line("transport " + std::to_string(id) + " handed its artifact to the research station");
        } else if (trip::FreeSlots(station) > 0) {
            failed = true;
            log::Line("LOCAL: transport " + std::to_string(id) + " is docked at the research station and still holds " +
                      std::to_string(held) + " artifact" + S(held) + " with a slot free");
        } else {
            log::Line("transport " + std::to_string(id) +
                      " waits at the research station with its artifact until a research slot is free");
        }
    }
    log::Line("the artifact trip is over");
    tripFailures_ = failed ? tripFailures_ + 1 : 0;
    tripTransports_.reset();
    run_.reset();
    if (tripBetweenChecks_) {
        tripBetweenChecks_ = false;
        done_ = finishing_;
        return;
    }
    if (finishing_ || tripForFullStation_) {
        EndCheck(system, player, now);
        return;
    }
    actAt_ = now + Pause();
}

}  // namespace hades::watcher
