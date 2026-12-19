// The pilot's side of the service: the scan's progress kept across its stretches, the scan stretch itself, and the
// metrics' alerts and steering read from it. argus-service keeps the requests and decides (internal/scheduler);
// service_driven.cpp does the work it asks for.
#include "service.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "log.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "scan_job.hpp"
#include "service_parts.hpp"
#include "tap.hpp"

namespace hades::pilot::service {

namespace parts {

std::recursive_mutex lock;
std::shared_ptr<::hades::pilot::scan::ScanProgress> scan;
std::shared_ptr<::hades::pilot::scan::ScanProgress> lastScan;
std::atomic<bool> inGame{false};

}  // namespace parts

using namespace parts;

// What needs doing, for the metrics' alerts row: a fail when the scan's wanted result can no longer come
// (ScanProgress.Unreachable), kept after the scan until another is asked for, a warning while the scan under way plans
// crystals or has spent them, one while the scan asked for alongside cannot start yet (ScanProgress.AlongsideHeld), and
// one while a surprise holds the Miner stopped (RollFreeze). The strategic artifact's alerts come from the live
// document. Called with the lock held.
Json parts::Alerts() {
    ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
    Json alerts = Json::array();
    auto alert = [&](const char *name, const char *level, const std::string &text) {
        alerts.push_back({{"name", name}, {"level", level}, {"text", text}});
    };
    const auto &either = scan ? scan : lastScan;
    if (either && either->Unreachable) alert("counter_unreachable", "fail", *either->Unreachable);
    if (scan && (scan->PlannedCrystals > 0 || scan->SpentCrystals > 0)) {
        alert("crystals", "warn",
              "the scan plans " + std::to_string(scan->PlannedCrystals) + " crystals and has spent " +
                  std::to_string(scan->SpentCrystals));
    }
    if (scan && scan->AlongsideHeld) alert("alongside_held", "warn", *scan->AlongsideHeld);
    if (scan && scan->FrozenUntil && *scan->FrozenUntil > utc::Now()) {
        alert("roll_freeze", "warn",
              scan->FreezeWhy.value_or("") + ": the Miner is held stopped until " +
                  utc::HourMinute(*scan->FrozenUntil) + "Z");
    }
    return alerts;
}

// The scan's room to steer, for the metrics' steering signal: the planned counter and its planned finish; for the
// SteeringSpan counters back, the planned one and as many forward, null for out of reach, 0 for free, ByBrake or
// ByMiner for a free lever, or the crystals a speed-up takes (ScanProgress.ReachWithLevers); each lever's options
// (SteerRoom); how far each lever can still go (ScanProgress.LeverRoom); and the phone's windows of at least
// PhoneWindowShortest (policy::PhoneWindows). Null with no scan planned. It never fails the heartbeat. Called with
// the lock held.
namespace {
constexpr int SteeringSpan = 10;
const Ticks PhoneWindowShortest = utc::Minutes(10);
}  // namespace

Json parts::Steering(Time now) {
    try {
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        if (!scan || !scan->PlannedCounter || !objects::Tables()) return nullptr;
        static const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
        static const game::MethodName PremiumForTime{LogicGlobals, "GetNumPremiumCurrencyForTime", 1};
        auto reach = scan->ReachWithLevers(
            now, [](int seconds) { return game::Run<int>(PremiumForTime, objects::Globals(), seconds); }, SteeringSpan);
        if (!reach) return nullptr;
        Json reachJson = Json::array();
        for (const auto &value : *reach) reachJson.push_back(value ? Json(*value) : Json());
        // When each counter comes and goes (Unix seconds), for the dashboard's table of counters.
        Json counters = Json::array();
        for (const auto &row : scan->Windows(SteeringSpan)) {
            counters.push_back({{"offset", row.Offset},
                                {"counter", row.Counter},
                                {"reached", utc::UnixSeconds(row.Reached)},
                                {"until", row.Until ? Json(utc::UnixSeconds(*row.Until)) : Json()}});
        }
        Json levers = Json::array();
        for (const auto &[offset, option] : scan->LeversAround(now, SteeringSpan)) {
            levers.push_back({{"offset", offset},
                              {"counter", option.Counter},
                              {"lever", option.Lever},
                              {"how", option.How},
                              {"until", utc::UnixSeconds(option.Until)}});
        }
        Json room;
        if (auto most = scan->LeverRoom(now)) {
            room = {{"brakeBack", most->BrakeBack},
                    {"brakeForward", most->BrakeForward},
                    {"minerForward", most->MinerForward}};
        }
        std::vector<Time> points = scan->RollsAt;
        for (Time action : scan->Actions()) points.push_back(action);
        Json windows = Json::array();
        for (const auto &[opens, closes] : policy::PhoneWindows(points, scan->FinishAt, now, PhoneWindowShortest)) {
            windows.push_back({{"opens", utc::UnixSeconds(opens)}, {"closes", utc::UnixSeconds(closes)}});
        }
        return {{"counter", *scan->PlannedCounter},
                {"finish", scan->FinishAt ? Json(utc::UnixSeconds(*scan->FinishAt)) : Json()},
                {"reach", reachJson},
                {"counters", counters},
                {"levers", levers},
                {"room", room},
                {"windows", windows}};
    } catch (const std::exception &) {
        return nullptr;
    }
}

ScanStretched parts::ScanStretch(const std::string &state, const std::string &outFolder, const ScanSettings &settings,
                                 bool shipments, const std::shared_ptr<::hades::pilot::scan::ScanProgress> &progress,
                                 bool dryRun, Callbacks &callbacks) {
    bool sendNothing = dryRun || settings.DryRun;
    tap::SetHomeStarCommandTypes(sendNothing ? tap::Commands{} : tap::ScanJobCommands(shipments, settings.Mining));
    {
        ::hades::game::LockGuard guard(::hades::pilot::scan::progressLock);
        progress->StopReason.reset();
    }
    inGame = true;
    ScanStretched stretch;
    stretch.result = ::hades::pilot::scan::ScanSector(
        state, outFolder, settings.Hex, settings.Want, settings.Toward, settings.Wait, settings.MaxCrystals,
        sendNothing, shipments, settings.Counter, settings.Face, settings.AllowPlanetArtifacts, callbacks,
        progress.get(), settings.Mining, settings.Alongside, settings.Smile, settings.Candidates);
    inGame = false;
    program::parts::activeShipping = nullptr;
    home_live::Rewrite();
    stretch.interrupted = program::parts::stopping;
    {
        ::hades::game::LockGuard guard(::hades::pilot::scan::progressLock);
        stretch.stopReason = progress->StopReason;
        stretch.revealed = progress->Revealed;
    }
    return stretch;
}

bool TestStopping() { return program::parts::stopping; }
void SetTestStopping(bool value) { program::parts::stopping = value; }

}  // namespace hades::pilot::service
