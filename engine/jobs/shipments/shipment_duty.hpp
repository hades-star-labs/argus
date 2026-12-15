// The shipment part of a job's login (ShipmentDuty in watcher/ShipmentDuty.cs), shared by the mining job and the scan
// job (with --shipments yes), which step it from their own loops. From Begin's time it checks whether a run is ready
// (only when the shipments waiting fill a transport's hold or a holder is full, shipment_plan::Readiness), plans the
// cheapest run in hydrogen (on a copy of the star in the background, so the client keeps ticking) and, when the
// hydrogen stored covers it with HydrogenReserve to spare, flies it leg by leg (ShipmentRun). The run is planned twice
// when a transport could go into the player's saved Shipments loadout, as fitted and in that loadout, and flies in it
// only when that plan earns more credits per hydrogen (PlanRun, the user's request of 24 November 2026); the loadout
// goes on first. After a run it checks again: with untilNoneReady until no run is ready, shipments made during the run
// included; otherwise only when the plan left shipments for later, up to RunsPerVisit runs.
//
// A run flies only when the credits it delivers fit in the account's credit storage, after credits another duty has
// on the way: the game adds no more than the storage holds, so a delivery into a full storage is lost. With no room at
// all it does not plan. Shipments not flown wait at their holders.
//
// Artifacts go first (the user's rule, 17 November 2026): before each check for a run it flies the trips that take
// artifacts to the research station while the station has slots free for them (artifact_trip), up to TripsPerCheck,
// with the same hydrogen reserve, and between checks it looks for such a trip every ArtifactCheckEvery, and at once
// when an artifact lands on a holder. While an artifact waits that a trip could take, no shipment run flies and no
// transport goes into the Shipment Drone loadout: a run planned when one landed is dropped, and an idle transport
// holding shipments unloads them where it is docked to fetch it (FreeForArtifacts). After any loadout swap nothing is
// planned or flown until the transport wears it, so a plan never counts the old hold. With artifactsFromHolders the
// trips also fetch artifacts waiting on planets and moons; while the station is full, one such artifact is fetched
// only when the check ends with no run flown, and its transport waits at the station for a slot. When no empty
// transport's hold takes an artifact waiting, one goes into the player's saved Shipments loadout first
// (artifact_trip::BiggerHold, the user's request of 18 November 2026), and the drone's loadout goes back on only once
// no trip waits for that hold.
//
// With drones, it works the Shipment Drone: while the hydrogen stored covers a launch after the run, the run stages
// shipments for the drone and leaves the drone's work alone (shipment_plan::DroneStaging); a plan whose hydrogen would
// leave too little for a launch is made again without staging. At the end of a check it launches the drone when a
// holder in its reach is about to fill, the hydrogen is spare and the credit storage has room for the payout, first
// flying the drone's transport into the reach when it is docked outside it.
#pragma once

#include "game.hpp"
#include "plan_background.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"
#include "utc.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher {

// Hydrogen left in storage after a shipment run, at the least (MineJob.cs).
constexpr int HydrogenReserve = 50;
// Shipment runs a visit flies at most: when a run's plan left shipments for later (more than
// shipment_plan::MaxShipments were waiting), another is planned once it is over (MineJob.cs).
constexpr int RunsPerVisit = 4;

class ShipmentDuty {
public:
    using Send = std::function<bool(game::Object *command)>;

    ShipmentDuty(Send send, bool dryRun, bool untilNoneReady, bool artifactsFromHolders, bool drones);
    ~ShipmentDuty();

    bool Done() const { return done_; }
    void AskCheck() { checkAsked_ = true; }
    void AskTrip() { tripAsked_ = true; }
    // The login is over: a plan still being worked out is stopped.
    void End();
    // A run's plan is being worked out in the background.
    bool Planning() const { return planning_ && !planning_->Completed(); }
    // Commands are being sent: leaving now would leave a transport partway through its route, or a launch unseen.
    bool Flying() const;
    // Shipment work is under way: a check from its time until it is done, a run, trip or the drone's move in the air,
    // a run being planned, a launch unseen, or a loadout not yet worn.
    bool Busy() const;
    // The credits the run being flown was planned to deliver, all of them until it is over, and at most what the
    // drone out pays.
    int CreditsOnTheWay() const;
    void Begin(utc::Ticks at);
    // No new run from now on; one being flown is finished first.
    void Finish();
    // creditsComing: credits another duty has on the way, such as research collected but not yet paid.
    void Step(game::Object *system, game::Object *player, utc::Ticks now, int creditsComing = 0);
    // Whether an artifact other than the strategic one, waiting on a holder, is about to go to the research station.
    bool WillFetch(game::Object *system, game::Object *player);

    // How the runs lay out shipments for the drone in its reach.
    shipment_plan::DroneLayout Layout = shipment_plan::DroneLayout::Grouped;

    // The latest plan's cancel flag, or none: the bridge's twin mirrors it for the tests.
    const std::atomic<int> *PlanCancel() const { return planCancel_.get(); }
    int PlanCancelNumber() const { return planCancelNumber_; }

private:
    using Hubs = std::pair<game::Ref, game::Ref>;

    void DropPlan();
    void Fly(shipment_plan::Result plan, utc::Ticks now);
    std::shared_ptr<plan_background::Task> PlanRun(game::Object *system, game::Object *player,
                                                   const std::optional<shipment_plan::DroneStaging> &drone);
    void NoRun(game::Object *system, game::Object *player, utc::Ticks now, const std::optional<std::string> &line);
    void EndCheck(game::Object *system, game::Object *player, utc::Ticks now);
    bool EquipDrone(game::Object *system, game::Object *player);
    bool FitForArtifacts(game::Object *system, game::Object *player);
    bool FreeForArtifacts(game::Object *system, game::Object *player);
    bool LoadoutPending(game::Object *system, utc::Ticks now);
    std::optional<shipment_plan::DroneStaging> DroneStaging(game::Object *system, game::Object *player);
    bool StartDrone(game::Object *system, game::Object *player, utc::Ticks now);
    bool MoveOrLaunch(game::Object *system, game::Object *player, utc::Ticks now);
    void StepLinks(game::Object *system, game::Object *player, utc::Ticks now);
    bool SendLaunch(game::Object *system, game::Object *player, utc::Ticks now);
    void LaunchSeen(game::Object *system, game::Object *player, utc::Ticks now, utc::Ticks sent);
    void NoteLandings(game::Object *system, int64_t playerId, utc::Ticks now);
    std::optional<int> GatherHydrogen(game::Object *system, game::Object *player, const shipment_plan::Result &round);
    bool StartGather(game::Object *system, game::Object *player, utc::Ticks now, bool betweenChecks);
    bool StartTrip(game::Object *system, game::Object *player, utc::Ticks now, bool whenFull,
                   bool betweenChecks = false);
    void TripOver(game::Object *system, game::Object *player, utc::Ticks now);
    void StartRun(shipment_plan::Result plan, utc::Ticks now);

    struct LoadoutSent {
        int ShipId;
        std::shared_ptr<game::Handle> Design;
        utc::Ticks SentAt;
    };

    Send send_;
    bool dryRun_, untilNoneReady_, artifactsFromHolders_, drones_;
    utc::Ticks actAt_ = utc::Ticks::max();
    bool done_ = false;
    bool droneFitSent_ = false, holdFitSent_ = false;
    std::optional<std::pair<int, std::shared_ptr<game::Handle>>> runFit_;
    std::optional<shipment_plan::Result> flyAfterFit_;
    // Kept with flyAfterFit_: the plan task whose star copy its nodes come from.
    std::shared_ptr<plan_background::Task> flyAfterFitTask_;
    std::shared_ptr<plan_background::Task> planning_;
    std::shared_ptr<std::atomic<int>> planCancel_;
    int planCancelNumber_ = 0;
    std::unique_ptr<ShipmentRun> run_;
    int runs_ = 0;
    int runCredits_ = 0;
    bool moreWaiting_ = false;
    bool finishing_ = false;
    int creditsComing_ = 0;
    std::optional<std::vector<int>> tripTransports_;
    bool tripForFullStation_ = false, tripBetweenChecks_ = false;
    int trips_ = 0, tripFailures_ = 0;
    utc::Ticks tripCheckAt_{};
    int holdersNoted_ = -1;
    std::optional<std::set<int>> waitingSeen_;
    bool freeSent_ = false;
    bool gathering_ = false, gatherBetweenChecks_ = false;
    std::optional<LoadoutSent> loadoutSent_;
    utc::Ticks lastNow_{};
    std::optional<shipment_plan::DroneStaging> drone_;
    bool replanned_ = false;
    int unflownFuel_ = 0;
    bool moving_ = false;
    int launchTarget_ = 0;
    std::optional<utc::Ticks> launchSentAt_;
    std::optional<std::vector<Hubs>> links_;
    utc::Ticks linkAt_{};
    std::optional<utc::Ticks> linkSentAt_;
    std::set<int> shipsBeforeLaunch_;
    int launchPayout_ = 0, dronePayout_ = 0;
    std::atomic<bool> checkAsked_{false}, tripAsked_{false};
    // The hydrogen a gathering round costs, measured by flying it on a copy of the star, kept for the same round.
    std::optional<std::pair<std::string, std::optional<int>>> gatherHydrogen_;
};

}  // namespace hades::watcher
