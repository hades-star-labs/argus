// The scan job's planning: what a scan's finish can be and which to take, the forecast of the counter's rolls on a copy
// of the star, the free levers' room to steer it, what is kept across logins, and the holds on planning (a trip
// fetching an artifact, shipment work under way, a surprise). The job's loop is scan_job.cpp.
//
// What a scan reveals is drawn when it finishes, from the star's random counter then (home_star). The start command
// draws nothing, so the counter's other rolls go on as they would without the scan. A finish between two rolls
// therefore has one result, and a crystal speed-up finishes the scan at the moment it runs, for the crystals the time
// left costs (LogicGlobals.GetNumPremiumCurrencyForTime).
#pragma once

#include "artifact_brake.hpp"
#include "game.hpp"
#include "game_objects.hpp"
#include "utc.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::pilot::mining {
class MiningDuty;
}
namespace hades::pilot {
class ShipmentDuty;
}

namespace hades::pilot::scan {

using game::Object;
using objects::Vector2;
using Hex = std::pair<int, int>;

// No speed-up above this, which Tap enforces.
constexpr int MaxSpeedUpCrystals = 100;
// What a started scan may spend to keep its planned result.
constexpr int RescueCrystals = 100;
constexpr double DistanceTolerance = 10;
// With --face, a result this much further from the aim than the nearest reachable one still counts as level with it,
// so the face decides between them: an eighth of a hex's 4,000-unit edge.
constexpr double FaceBand = 500;
// How many of a dry run's best finishes get a viewer document each (WriteCandidates).
constexpr int CandidatesShown = 12;
constexpr utc::Ticks ScanSettle = utc::Seconds(5);
constexpr utc::Ticks CommandWait = utc::Seconds(60);
// How often a scan waiting for its --want planet plans again when the counter keeps to the plan.
constexpr utc::Ticks WantReplanEvery = utc::Minutes(10);
// How often a start the game refused is tried again.
constexpr utc::Ticks StartRetryEvery = utc::Seconds(30);
// Before the start, a plan may stop the Miner with the target up to this far past the scan's earliest finish.
constexpr utc::Ticks MinerStopSlack = utc::Minutes(60);
constexpr utc::Ticks AlongsideCheckEvery = utc::Seconds(5);
// How long after this scan's planned finish the scan alongside reveals at the earliest: room for the finish to move.
constexpr utc::Ticks AlongsideMargin = utc::Minutes(60);
// How often a running scan works its levers' room out again.
constexpr utc::Ticks RoomRefresh = utc::Minutes(30);
inline const char *const EmptySector = "empty";
inline const char *const LeverBrake = "brake";
inline const char *const LeverMiner = "miner";
inline const char *const BrakeFile = "brake.json";

// The game's tick rate, set from the data tables (Globals TicksPerSecond).
int TicksPerSecond();
// Room left on both sides of a chosen finish for the server to schedule a command a moment after it is sent.
int MarginTicks();
// How long before the start the fresh check runs.
int PreStartCheckTicks();

// One way to finish: started at StartTick (none when the scan already runs) and finished at FinishTick, both in ticks
// from the plan, by itself or by a speed-up for Crystals, on the counter after Rolls of the copy's rolls. Face is the
// revealed hex's home_star::Face, or home_star::Smile with --face smile, worked out only for a plan made with --face.
// Compared by value, as the C# record is.
struct ScanOption {
    int Rolls = 0;
    std::optional<int> StartTick;
    int FinishTick = 0;
    bool LeftAlone = false;
    int Crystals = 0;
    std::string Result;
    bool HasWanted = false;
    std::optional<double> Distance;
    std::optional<double> Face;
    bool operator==(const ScanOption &other) const = default;
};

// A plan and what the live star is checked against: the copy's rolls in ticks from the plan, from Counter at Tick.
struct ScanPlan {
    std::vector<ScanOption> Options;
    std::optional<ScanOption> Chosen;
    std::vector<int> RollTicks;
    int Counter = 0;
    int Tick = 0;
    bool Started = false;
    // Made with the Miner kept at work; false with the Miner stopped (PlanMinedTo) or without --mining.
    bool Mining = false;
    // Kept at work only until the counter reaches the target in time without it (PlanMinedTo).
    bool MiningToTarget = false;
    // The scan's time, or with Started its time left.
    int ScanTicks = 0;
    // Ticks from the plan before which no scan may start: its scanner is still being built.
    int EarliestStart = 0;

    int ExpectedCounter(int tick) const;
};

// A brake under way and the player whose copy carries it out.
using Braking = std::optional<std::pair<artifact_brake::Plan, game::Ref>>;

// `started`: the scan of `target` runs on `scanner` with `scanTicks` left. Otherwise `scanner` is idle, and the scan
// takes `scanTicks` and may start any time up to `waitTicks` from now. A copy of the star played on to the last
// possible finish gives the counter's rolls; the stretch between two rolls is a window of finishes with one result,
// the counter after that many rolls, and a finish is kept MarginTicks inside its window. In each window the scan
// finishes by itself when it can (free), or else is started at once and sped up as late in the window as allowed,
// for what the time left costs, within `budget`. miningPlayer: the player whose Miners the job keeps at work through
// the scan, which the copy then does too, or with keepMining false stops at once; null for none. earliestStart: ticks
// from now before which the scan may not start, while its scanner is still being built. face: each option carries the
// revealed hex's home_star::Face, or with smile its home_star::Smile.
ScanPlan PlanScanFinish(Object *system, Object *scanner, Hex target, bool started, int scanTicks, int waitTicks,
                        int budget, const std::optional<std::string> &want, std::optional<Vector2> toward,
                        std::optional<int> wantCounter, std::optional<double> keepDistance = std::nullopt,
                        const std::optional<std::string> &keepResult = std::nullopt, bool face = false,
                        Object *miningPlayer = nullptr, int earliestStart = 0, const Braking &brake = std::nullopt,
                        bool keepMining = true, bool smile = false);

// Work on a copy of the star that its owner has stopped: thrown at the copy's next tick once the flag the thread was
// given (SetPlanStop) is set. A login's end stops its planning this way before the client goes, since a copy ticked
// after the next login has made its client fails in the game's code, and on this runtime that ends the process.
struct PlanStopped : std::runtime_error {
    PlanStopped() : std::runtime_error("the plan was stopped") {}
};

// The flag the calling thread's ticks of star copies check (ForecastRolls); null for none.
void SetPlanStop(const std::atomic<bool> *stop);

// The ticks, counted from now, at which the counter rolls over the next `ticks` ticks: a copy of the star played on
// with no commands, but with `miningPlayer`'s Miners kept at work when given (MiningDuty::Forecast), or with
// keepMining false stopped, each roll at the tick that made it. brake: a brake under way, which the copy carries out
// too. from: the wall clock time of the copy's start (now when not given). mineForTicks: with the Miners kept at work,
// how long before they are stopped. mineFields: the Miners stop the moment that many asteroids are mined out.
std::vector<int> ForecastRolls(Object *system, int ticks, Object *miningPlayer = nullptr,
                               const Braking &brake = std::nullopt, bool keepMining = true,
                               std::optional<utc::Time> from = std::nullopt,
                               int mineForTicks = std::numeric_limits<int>::max(),
                               int mineFields = std::numeric_limits<int>::max());

// With --mining yes and a counter to steer to: the plan with the Miners stopped now when the counter still reaches
// `target` in time without them (MinerStopBanks), else the plan with them kept at work. Only the kept plan's lines are
// logged. When the Miner kept at work to the end would bring the target in time, it is kept at work only until it can
// stop (MiningToTarget).
ScanPlan PlanMinedTo(std::optional<int> target, const std::function<ScanPlan(bool keepMining)> &make);
bool MinerStopBanks(const ScanPlan &plan, int target);

// While strict (a scan not yet started), the first of RankScans among the options holding the wanted planet; none
// when no option is within the budget, and, while strict, when none holds it. wantRolls (--counter) narrows the
// options to the finishes on that counter. A started scan (not strict) spends only what keeping its plan needs (see
// scan_plan.cpp).
std::optional<ScanOption> ChooseScan(std::vector<ScanOption> options, const std::optional<std::string> &want,
                                     bool strict, std::optional<int> wantRolls,
                                     std::optional<double> keepDistance = std::nullopt,
                                     const std::optional<std::string> &keepResult = std::nullopt, bool face = false);
// Finishes best first, as the job ranks them before a start.
std::vector<ScanOption> RankScans(const std::vector<ScanOption> &options, bool face);

// Whether the revealed hex is what --want asks for: a planet of that type, or for EmptySector a sector whose
// yellow_star_sectors row has no planet types, no Cerberus base and no Blue Star anomaly.
bool HoldsWanted(Object *system, Hex target, const std::optional<std::string> &want);
std::string WantLabel(const std::string &want);
// The window of `wanted` closes before a scan started as soon as it may could finish by itself.
bool WindowClosesBeforeAFinish(const ScanPlan &plan, int wanted);

// How many of `before`'s asteroids are gone from the star: mined out (a field that grows back is a new object).
int MinedOut(Object *system, const std::set<int> &before);
// The star's asteroid fields by object ID.
std::set<int> FieldIds(Object *system);
// A scan's time in ticks and its cost in credits from the scanner that will run it; for a scanner still being built,
// read from a copy of the star with its construction finished.
std::pair<int, int> ScanTimeAndCost(Object *system, Object *sector, Object *beingBuilt);

// Whether the scan of `beside` may start now beside this job's scan of `target`, with which scanner, or why not.
std::pair<game::Ref, std::optional<std::string>> AlongsideStart(Object *system, Object *player, Hex beside, Hex target,
                                                                const std::optional<std::string> &ownResult,
                                                                std::optional<int> ownFinishTicks, bool ownStarted,
                                                                int ownCost);
// The account's scanner next to the hex that is scanning another hex, or null.
Object *BusyScannerNextTo(Object *system, int64_t playerId, Object *sector);
// The account's scanner next to the hex that is still being built or upgraded, with the seconds it has left.
std::optional<std::pair<game::Ref, int>> ScannerBeingBuilt(Object *system, int64_t playerId, Object *sector);
// Why the scan job stops rather than wait for its trips to clear the account's planets and moons of artifacts, or none.
std::optional<std::string> ArtifactsBlockStart(Object *system, Object *player, bool allowed, bool fetching);

// A counter at the finish that one of the free levers can still bring, how, and until when it can be done.
struct LeverOption {
    int Counter = 0;
    std::string Lever, How;
    utc::Time Until{};
    bool operator==(const LeverOption &other) const = default;
};
// The room the free levers give a running scan (see scan_plan.cpp).
std::vector<LeverOption> SteerRoom(Object *system, Object *player, int finishTicks, int counter,
                                   const std::optional<artifact_brake::Plan> &brake, bool mining, bool minerAtWork,
                                   int span, utc::Time now);

void LogPlan(const ScanPlan &plan, const std::optional<std::string> &towardLabel);
void LogExtraRolls(Object *system, Object *scanner, Hex target, const ScanPlan &plan, std::optional<Vector2> toward,
                   const std::optional<std::string> &towardLabel);

// Kept across logins: the result last planned, which the hex is checked against once revealed.
struct ScanProgress {
    std::optional<std::string> Planned;
    std::optional<double> PlannedDistance;
    std::vector<utc::Time> RollsAt;
    std::optional<utc::Time> FinishAt, StartAt;
    bool Started = false, Revealed = false;
    std::optional<int> StopReason;
    std::optional<std::string> Unreachable, AlongsideHeld;
    int PlannedCrystals = 0, SpentCrystals = 0;
    std::optional<std::string> FreezeWhy;
    std::optional<utc::Time> FrozenUntil;
    utc::Time NotedAt{};
    int CounterAtNote = 0;
    std::optional<int> PlannedCounter;
    std::optional<utc::Ticks> ScanTime;
    std::optional<utc::Time> NaturalFinish, EarliestStart;
    int Credits = 0, Crystals = 0, ScanCost = 0;
    std::optional<int> TargetCounter;
    std::optional<artifact_brake::Plan> Brake;
    std::vector<LeverOption> Levers;
    std::optional<utc::Time> LeversAt;

    static constexpr int NeedsCredits = -2;
    static constexpr int NotEnoughCrystals = -3;
    static constexpr int ByBrake = -4;
    static constexpr int ByMiner = -5;

    std::vector<utc::Time> Actions() const;
    std::optional<utc::Time> ActionAt(utc::Time now) const;
    void Note(const ScanPlan &plan, int now);
    struct Window {
        int Offset, Counter;
        utc::Time Reached;
        std::optional<utc::Time> Until;
    };
    std::vector<Window> Windows(int span) const;
    // Each entry: none for no, or the value (0 free, crystals, or one of the negative constants above).
    std::optional<std::vector<std::optional<int>>> ReachAround(utc::Time now,
                                                               const std::function<int(int)> &crystalsFor,
                                                               int span) const;
    std::optional<std::vector<std::optional<int>>> ReachWithLevers(utc::Time now,
                                                                   const std::function<int(int)> &crystalsFor,
                                                                   int span) const;
    struct Room {
        int BrakeBack, BrakeForward, MinerForward;
    };
    std::optional<Room> LeverRoom(utc::Time now) const;
    std::vector<std::pair<int, LeverOption>> LeversAround(utc::Time now, int span) const;
};

// Held by the scan job while it changes a progress it was given, and by the service while it reads one
// (scan_job.cpp).
extern std::recursive_mutex progressLock;

// The brake kept in the state folder until done, as System.Text.Json writes the C# record.
void StartBrake(const std::string &state, ScanProgress &progress, const artifact_brake::Plan &brake);
void EndBrake(const std::string &state, ScanProgress &progress);
std::optional<artifact_brake::Plan> LoadBrake(const std::string &state);
std::string BrakeJson(const artifact_brake::Plan &brake);
std::optional<artifact_brake::Plan> BrakeFromJson(const std::string &text);

// The user's rule: an artifact that lands on one of the account's holders goes to the research station before
// anything else; while the shipment duty will fetch one, Step says to hold planning (see scan_plan.cpp).
class FetchHold {
public:
    static constexpr utc::Ticks FetchWait = utc::Minutes(15);
    bool Step(Object *system, Object *player, ShipmentDuty *shipping, utc::Time now);

private:
    void GiveUp(const std::vector<std::pair<game::Ref, game::Ref>> &waiting, const std::optional<std::string> &line);
    std::set<int> givenUp_;
    std::optional<std::set<int>> seen_;
    std::optional<utc::Time> since_;
    utc::Time checkedAt_{};
};

// The user's rule of 19 November 2026: no new plan is made while shipment work moves things about, for at most
// HoldLimit from when it fell due.
class PlanWait {
public:
    static constexpr utc::Ticks HoldLimit = utc::Minutes(15);
    bool Hold(bool due, bool busy, utc::Time now);

private:
    std::optional<utc::Time> since_;
    bool over_ = false;
};

// The user's rule of 19 November 2026: each surprise stops the Miner and holds it stopped for Grace.
class RollFreeze {
public:
    static constexpr utc::Ticks Grace = utc::Minutes(30);
    const std::optional<utc::Time> &Until() const { return until_; }
    const std::optional<std::string> &Why() const { return why_; }
    void Surprise(const std::string &why, utc::Time now, mining::MiningDuty *mining);
    bool Holds(utc::Time now) const { return until_ && now < *until_; }
    // True once, when a hold has just ended.
    bool Ended(utc::Time now);

private:
    std::optional<utc::Time> until_;
    std::optional<std::string> why_;
};

// Keeps the mining duty to the plan's choice (PlanMinedTo), saying so when it changes; returns the choice.
std::optional<bool> SteerMiner(bool requestMining, const ScanPlan &plan, mining::MiningDuty *mining,
                               std::optional<bool> atWork, std::optional<int> target, RollFreeze &freeze);

}  // namespace hades::pilot::scan
