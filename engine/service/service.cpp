#include "service.hpp"

#include "control_link.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "mining.hpp"
#include "scan_job.hpp"
#include "log.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "qs_watch.hpp"
#include "service_parts.hpp"
#include "session.hpp"
#include "tap.hpp"

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

namespace hades::pilot::service {

namespace parts {

std::recursive_mutex lock;
ServiceRequests requests;
std::string requestsPath;
std::shared_ptr<::hades::pilot::scan::ScanProgress> scan;
std::shared_ptr<::hades::pilot::scan::ScanProgress> lastScan;
Time nextLogin{};
std::string activity = "starting";
std::atomic<bool> inGame{false};
std::atomic<bool> holding{false};
Time holdUntil{};
std::atomic<int> changes{0};
std::atomic<bool> idle{false};

void LoginAt(Time when) {
    ::hades::game::LockGuard guard(lock);
    nextLogin = when;
    requests.NextVisit = when;
    requests.Save(requestsPath);
}

void ChangeRequests(const std::function<void(ServiceRequests &)> &change, bool interrupt) {
    {
        ::hades::game::LockGuard guard(lock);
        change(requests);
        program::parts::drones = requests.Drones;
        program::parts::miningOn = requests.Mining;
        program::parts::research = requests.Research;
        mining::reserve = requests.Reserve;
        requests.Save(requestsPath);
    }
    changes++;
    if (interrupt) program::parts::stopping = true;
}

}  // namespace parts

namespace {

namespace fs = std::filesystem;
using namespace parts;
using program::parts::Seconds;
using namespace std::chrono_literals;

constexpr double DefaultMineEveryMinutes = 60;
constexpr double DefaultMineJitterMinutes = 10;
const Ticks HeartbeatEvery = utc::Seconds(15);
// A read of the flare-up's timers: at most this long, and after one that failed, the next no sooner than PeekRetry.
const Ticks PeekLimit = utc::Minutes(5);
const Ticks PeekRetry = utc::Minutes(60);

std::mt19937_64 &Random() {
    static std::mt19937_64 random{std::random_device{}()};
    return random;
}

double NextDouble() { return std::uniform_real_distribution<double>(0, 1)(Random()); }

void Activity(const std::string &text) {
    ::hades::game::LockGuard guard(lock);
    if (activity != text) {
        activity = text;
        log::Line("service: " + text);
    }
}

// Until the time comes, the service stops, or a request changes.
void ServiceWait(std::optional<Time> until) {
    int seen = changes;
    while (!program::parts::shutdown && (!until || utc::Now() < *until) && changes == seen) {
        ::hades::game::Sleep(200ms);
    }
}

}  // namespace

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

namespace {

// The service's state for the metrics exporter, rewritten whole every HeartbeatEvery: when it was written and when the
// service next logs in, both Unix seconds (the login null while logged in or never), whether it is logged in, and what
// it is doing. A file not rewritten for a while means the service is down. Written as System.Text.Json writes it with
// no options: on one line, nulls kept.
void WriteServiceState(const std::string &path) {
    Json state = Json::object();
    {
        ::hades::game::LockGuard guard(lock);
        Time now = utc::Now();
        std::optional<Time> next =
            policy::NextLogin(idle, inGame, holding, holdUntil, requests.PausedUntil, nextLogin, now);
        state["updated"] = utc::UnixSeconds(now);
        state["inGame"] = inGame.load();
        state["activity"] = activity;
        state["nextLogin"] = next ? Json(utc::UnixSeconds(*next)) : Json(nullptr);
        state["alerts"] = Alerts();
        state["scan"] = Steering(now);
        state["flareStart"] = requests.FlareStart ? Json(utc::UnixSeconds(*requests.FlareStart)) : Json(nullptr);
        state["flareEnd"] = requests.FlareEnd ? Json(utc::UnixSeconds(*requests.FlareEnd)) : Json(nullptr);
        state["flarePrep"] = policy::InFlarePrep(requests.FlareStart, now);
        state["quantumUntil"] = requests.QuantumUntil ? Json(utc::UnixSeconds(*requests.QuantumUntil)) : Json(nullptr);
    }
    fs::create_directories(fs::path(path).parent_path());
    {
        std::ofstream file(path + ".partial", std::ios::trunc);
        file << state.dump();
        if (!file) throw std::runtime_error("could not write " + path + ".partial");
    }
    fs::rename(path + ".partial", path);
}

void StartHeartbeat(const std::string &path) {
    game::GameThread([path] {
        bool failed = false;
        while (!program::parts::shutdown) {
            try {
                WriteServiceState(path);
                failed = false;
            } catch (const std::exception &error) {
                if (!failed)
                    log::Line(std::string("LOCAL: the service state for the metrics was not written: ") + error.what());
                failed = true;
            }
            Time until = utc::Now() + HeartbeatEvery;
            while (!program::parts::shutdown && utc::Now() < until) ::hades::game::Sleep(200ms);
        }
    }).detach();
}

// When the research under way finishes, from the last home document (home_view: a research row is [state, seconds
// left, ...] with state 1 under research), or nullopt.
std::optional<Time> ResearchDone(const std::string &outFolder) {
    try {
        std::ifstream file(fs::path(outFolder) / "live" / "home.json");
        if (!file) return std::nullopt;
        std::stringstream text;
        text << file.rdbuf();
        Json document = Json::parse(text.str());
        Time written = utc::FromUnixMilliseconds(document.at("updated").get<int64_t>());
        std::optional<Time> done;
        for (const Json &building : document.at("home").at("buildings")) {
            auto research = building.find("research");
            if (research == building.end() || !research->is_object()) continue;
            for (const Json &item : research->at("items")) {
                if (item.at(0).get<int>() == 1) {
                    Time at = written + utc::Seconds(item.at(1).get<int>());
                    if (!done || at < *done) done = at;
                }
            }
        }
        return done;
    } catch (const nlohmann::json::exception &) {
        return std::nullopt;
    }
}

}  // namespace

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

namespace {

// One stretch of a scan: from logging in until the scan is over or the login is taken.
void RunScan(const std::string &state, const std::string &outFolder, const ServiceRequests &asked,
             const std::shared_ptr<::hades::pilot::scan::ScanProgress> &progress, bool dryRun, Callbacks &callbacks) {
    const ScanSettings &settings = *asked.Scan;
    Activity("scanning hex " + std::to_string(settings.Hex) + (settings.DryRun ? " (dry run)" : ""));
    ScanStretched stretch = ScanStretch(state, outFolder, settings, asked.Shipments, progress, dryRun, callbacks);
    if (program::parts::shutdown) return;
    bool interrupted = stretch.interrupted;
    std::optional<int> stopReason = stretch.stopReason;
    bool revealed = stretch.revealed;
    int result = stretch.result;
    if (stopReason == 103) {
        Time back;
        {
            ::hades::game::LockGuard guard(::hades::pilot::scan::progressLock);
            Time now = utc::Now();
            back = policy::ScanReturn(progress->RollsAt, progress->FinishAt, now, progress->ActionAt(now));
        }
        LoginAt(back);
        log::Line("the phone has the account; logging in again at " + utc::HourMinute(back) + "Z for the scan");
        return;
    }
    // A pause or a change of request; the loop decides what comes next.
    if (interrupted) return;
    // Revealed, refused, a dry run's plan written, or ended for good: the scan is over, and visits go on now.
    log::Line(revealed ? "the scan of hex " + std::to_string(settings.Hex) + " is over (result " +
                             std::to_string(result) + ")"
                       : "the scan of hex " + std::to_string(settings.Hex) + " ended without a reveal (result " +
                             std::to_string(result) + ")");
    ChangeRequests([](ServiceRequests &r) { r.Scan = std::nullopt; }, false);
    {
        ::hades::game::LockGuard guard(lock);
        lastScan = progress;
        scan = nullptr;
        home_live::SetPlannedScan(std::nullopt);
        LoginAt(utc::Now());
    }
}

}  // namespace

// A run that ended with no clean stop (on NativeAOT a game exception reaching the pilot's frames stops the process; or
// a crash, or the machine going down) leaves state/service.running behind. Docker starts the service again at once; it
// then waits AbnormalEndPause before logging in, so a login does not follow a login straight away, and after
// AbnormalEndsAllowed such ends in a day it pauses for AbnormalEndsHalt, until the pause is ended by hand (DELETE
// /api/pause). Each such end is a line (Unix seconds) in state/abnormal-ends.tsv.
namespace {
constexpr double AbnormalEndPauseMinutes = 30;
constexpr int AbnormalEndsAllowed = 3;
constexpr double AbnormalEndsHaltMinutes = 30 * 24 * 60;

std::optional<Time> PauseAfterAbnormalEnd(const std::string &state, Time now) {
    std::string marker = state + "/service.running";
    if (!fs::exists(marker)) return std::nullopt;
    std::string endsPath = state + "/abnormal-ends.tsv";
    {
        std::ofstream ends(endsPath, std::ios::app);
        ends << utc::UnixSeconds(now) << '\n';
    }
    int inADay = 0;
    std::ifstream ends(endsPath);
    int64_t at = 0;
    while (ends >> at) {
        if (at > utc::UnixSeconds(now) - 24 * 3600) inADay++;
    }
    if (inADay >= AbnormalEndsAllowed) {
        log::Line("service: the last run ended with no clean stop, " + std::to_string(inADay) +
                  " times in a day: logging in no more (DELETE /api/pause to go on; " + endsPath + ")");
        return now + utc::Minutes(AbnormalEndsHaltMinutes);
    }
    log::Line("service: the last run ended with no clean stop (" + std::to_string(inADay) +
              " in a day): no login for " + std::to_string((int)AbnormalEndPauseMinutes) + " minutes");
    return now + utc::Minutes(AbnormalEndPauseMinutes);
}
}  // namespace

int Serve(const std::string &state, const std::string &outFolder, const std::string &viewerFolder, int apiPort,
          int viewPort, bool dryRun, bool idleAsked, Callbacks &callbacks, std::optional<int> controlFd) {
    using program::parts::shutdown;
    using program::parts::stopping;
    {
        ::hades::game::LockGuard guard(lock);
        requestsPath = state + "/service.json";
        requests = ServiceRequests::Load(requestsPath);
        program::parts::drones = requests.Drones;
        program::parts::miningOn = requests.Mining;
        program::parts::research = requests.Research;
        mining::reserve = requests.Reserve;
        scan = requests.Scan ? std::make_shared<::hades::pilot::scan::ScanProgress>() : nullptr;
        Time now = utc::Now();
        nextLogin = requests.NextVisit && *requests.NextVisit > now ? *requests.NextVisit : now;
    }
    std::optional<Time> afterAbnormalEnd = PauseAfterAbnormalEnd(state, utc::Now());
    if (afterAbnormalEnd) {
        Time until = *afterAbnormalEnd;
        ChangeRequests(
            [&](ServiceRequests &r) {
                if (!r.PausedUntil || *r.PausedUntil < until) r.PausedUntil = until;
            },
            true);
    }
    std::ofstream(state + "/service.running") << utc::UnixSeconds(utc::Now()) << '\n';
    StartHttp(apiPort, viewPort, viewerFolder, outFolder);
    if (controlFd) link::Start(*controlFd, ControlAnswer);
    log::Line("the service is up: API on port " + std::to_string(apiPort) +
              (viewerFolder.empty() ? "" : ", viewer on port " + std::to_string(viewPort)) +
              (controlFd ? ", control link on descriptor " + std::to_string(*controlFd) : "") +
              (dryRun ? ", dry run" : "") + (idleAsked ? ", idle" : ""));
    bool stayIdle = idleAsked;
    if (!stayIdle && !fs::exists(state + "/login.info")) {
        log::Line(state + "/login.info is missing: link an account first; staying idle");
        stayIdle = true;
    }
    idle = stayIdle;
    StartHeartbeat(outFolder + "/live/service.json");
    int number = 1;
    Time peekRetryAt{};
    int tablesReloads = 0;  // logins in a row ended by new data tables
    bool scanFlareWarned = false;
    while (!shutdown) {
        stopping = false;
        Time now = utc::Now();
        ServiceRequests asked;
        std::shared_ptr<::hades::pilot::scan::ScanProgress> scanNow;
        Time planned;
        {
            ::hades::game::LockGuard guard(lock);
            asked = requests;
            scanNow = scan;
            planned = nextLogin;
        }
        if (holding && now >= holdUntil) {
            holding = false;
            log::Line("service: no update came; carrying on");
        }
        if (stayIdle || holding) {
            Activity(stayIdle ? "idle: never logs in" : "holding for an update");
            ServiceWait(stayIdle ? std::nullopt : std::optional(holdUntil));
            continue;
        }
        if (asked.PausedUntil && *asked.PausedUntil > now) {
            Time paused = *asked.PausedUntil;
            Activity("paused until " + utc::HourMinute(paused) + "Z");
            ServiceWait(paused);
            if (utc::Now() >= paused) {
                ChangeRequests([](ServiceRequests &r) { r.PausedUntil = std::nullopt; }, false);
                log::Line("the pause is over");
            }
            continue;
        }
        if (asked.Scan) {
            if (policy::FlareWatchDue(asked.FlareStart, asked.FlareEnd, now) && !scanFlareWarned) {
                log::Line("PROBLEM: a flare-up is under way but the scan of hex " + std::to_string(asked.Scan->Hex) +
                          " comes first; the Quantum Star is not watched until it is over");
                scanFlareWarned = true;
            }
            if (now < planned) {
                Activity("scan of hex " + std::to_string(asked.Scan->Hex) + ": back in at " + utc::HourMinute(planned) +
                         "Z");
                ServiceWait(planned);
                continue;
            }
            if (!scanNow) {
                // A scan asked for while none was kept (the C# service always made one with the request).
                ::hades::game::LockGuard guard(lock);
                scan = std::make_shared<::hades::pilot::scan::ScanProgress>();
                scanNow = scan;
            }
            RunScan(state, outFolder, asked, scanNow, dryRun, callbacks);
            continue;
        }
        // The flare-up's schedule: read its timers, then watch it from just before its start (a scan comes first).
        if (!asked.QuantumUntil) {
            std::optional<Time> peekDue =
                policy::FlarePeekDue(asked.FlareStart, asked.FlareEnd, asked.FlareReadAt, now);
            if (peekDue && *peekDue <= now && now >= peekRetryAt) {
                Activity("reading the Quantum Star's flare-up timers");
                inGame = true;
                qs_watch::Ended peeked = qs_watch::Watch(state, outFolder, number++, now + PeekLimit, callbacks, true);
                inGame = false;
                home_live::Rewrite();
                if (shutdown) break;
                if (peeked.reload) continue;
                if (peeked.timers) {
                    auto [start, end] =
                        policy::FlareFromTimers(peeked.timers->first, peeked.timers->second, *peeked.timersAt);
                    Time readAt = *peeked.timersAt;
                    ChangeRequests(
                        [&](ServiceRequests &r) {
                            r.FlareStart = start;
                            r.FlareEnd = end;
                            r.FlareReadAt = readAt;
                        },
                        false);
                    log::Line("flare-up: " + utc::DayHourMinute(start) + "Z to " + utc::DayHourMinute(end) +
                              "Z, as read now");
                } else {
                    peekRetryAt = utc::Now() + PeekRetry;
                    log::Line("flare-up: the timers could not be read (" + program::Describe(peeked.lost) +
                              "); trying again at " + utc::HourMinute(peekRetryAt) + "Z");
                }
                if (peeked.lost == 103) {
                    LoginAt(utc::Now() + utc::Minutes(10));
                    peekRetryAt = utc::Now() + utc::Minutes(10);
                }
                continue;
            }
            if (policy::FlareWatchDue(asked.FlareStart, asked.FlareEnd, now)) {
                Time until = *asked.FlareEnd + policy::FlareWatchMargin;
                ChangeRequests([&](ServiceRequests &r) { r.QuantumUntil = until; }, false);
                log::Line("flare-up: it begins at " + utc::HourMinute(*asked.FlareStart) +
                          "Z; watching the Quantum Star until " + utc::DayHourMinute(until) + "Z, with no home visits");
                LoginAt(now);
                continue;
            }
        }
        if (asked.QuantumUntil && *asked.QuantumUntil <= now) {
            ChangeRequests([](ServiceRequests &r) { r.QuantumUntil = std::nullopt; }, false);
            log::Line("the Quantum Star watch's time is up");
            LoginAt(now);
            continue;
        }
        if (asked.QuantumUntil) {
            if (now < planned) {
                Activity("Quantum Star watch: back in at " + utc::HourMinute(planned) + "Z");
                ServiceWait(planned);
                continue;
            }
            Activity("watching the Quantum Star until " + utc::HourMinute(*asked.QuantumUntil) + "Z");
            inGame = true;
            qs_watch::Ended ended = qs_watch::Watch(state, outFolder, number++, *asked.QuantumUntil, callbacks);
            inGame = false;
            home_live::Rewrite();
            if (shutdown) break;
            if (ended.reload) {
                log::Line("connecting again with the server's data tables");
                continue;
            }
            if (ended.flareOver) {
                // The next flare-up's timers are read afresh.
                ChangeRequests(
                    [](ServiceRequests &r) {
                        r.QuantumUntil = std::nullopt;
                        r.FlareStart = r.FlareEnd = r.FlareReadAt = std::nullopt;
                    },
                    false);
                log::Line("the flare-up is over; home visits resume");
                LoginAt(utc::Now());
                continue;
            }
            if (ended.lost) {
                // The phone has the account (103), or the connection failed: try again later, as the recorder does.
                Time back = utc::Now() + (ended.lost == 103 ? utc::Minutes(10) : utc::Minutes(1));
                if (program::parts::IsRefusal(ended.lost)) back = utc::Now() + utc::Minutes(60);
                LoginAt(back);
                log::Line("the Quantum Star watch lost its connection (" + program::Describe(ended.lost) +
                          "); back at " + utc::HourMinute(back) + "Z");
            }
            continue;
        }
        if (now < planned) {
            // Woken sooner for a read of the flare-up's timers, or the watch's start.
            Time wake = planned;
            std::optional<Time> peekDue =
                policy::FlarePeekDue(asked.FlareStart, asked.FlareEnd, asked.FlareReadAt, now);
            if (peekDue) wake = std::min(wake, std::max(*peekDue, peekRetryAt));
            if (asked.FlareStart) {
                Time watch = *asked.FlareStart - policy::FlareWatchLead;
                if (watch > now) wake = std::min(wake, watch);
            }
            Activity("next visit at " + utc::HourMinute(planned) + "Z");
            ServiceWait(wake);
            continue;
        }
        // In the run-up to a flare-up, no new Miner program: the home star is left idle for it.
        bool prep = policy::InFlarePrep(asked.FlareStart, now);
        Activity(prep ? "visiting (flare-up prep: no new Miner programs)" : "visiting");
        tap::SetHomeStarCommandTypes(dryRun ? tap::Commands{} : tap::MineCommands);
        inGame = true;
        program::parts::miningOn = asked.Mining && !prep;
        std::optional<int> reason = program::parts::MineVisitOnce(state, outFolder, number++, dryRun,
                                                                  asked.Mining && !prep, asked.Shipments, callbacks);
        program::parts::miningOn = asked.Mining;
        inGame = false;
        program::parts::activeShipping = nullptr;
        home_live::Rewrite();
        if (shutdown) break;
        // The server sent data tables newer than the client's: the client saved them and asked to restart. Log in
        // again at once with them, as `run` and the Quantum Star watch do, rather than an hour on (seen 15 December
        // 2026). Twice in a row at most: new tables every login would mean they are not being taken up.
        if (!reason && callbacks.ReloadRequested() && tablesReloads < 2) {
            tablesReloads++;
            log::Line("connecting again with the server's data tables");
            LoginAt(utc::Now());
            continue;
        }
        tablesReloads = 0;
        if (program::parts::IsRefusal(reason)) {
            log::Line("PROBLEM: the visit ended for good (" + program::Describe(reason) +
                      "); the service stays up and tries again in an hour");
        }
        Time next = policy::NextVisit(utc::Now(),
                                      utc::Minutes(DefaultMineEveryMinutes + NextDouble() * DefaultMineJitterMinutes),
                                      ResearchDone(outFolder));
        {
            ::hades::game::LockGuard guard(lock);
            next = policy::FlareNextVisit(next, requests.FlareStart, utc::Now());
        }
        bool scanAsked;
        {
            ::hades::game::LockGuard guard(lock);
            // A request that came during the visit (a scan or a Quantum Star watch) wants the login now.
            scanAsked = requests.Scan.has_value() || requests.QuantumUntil.has_value();
            if (!scanAsked) LoginAt(next);
        }
        if (!scanAsked) {
            log::Line("next visit at " + utc::HourMinute(next) + "Z" +
                      (reason == 103 ? " (the account was logged in on another device)" : ""));
        }
    }
    log::Line("the service is stopping");
    home_live::Rewrite();
    std::error_code ignored;
    fs::remove(state + "/service.running", ignored);  // a clean stop
    return 0;
}

void TestServeHttp(const std::string &state, const std::string &viewer, const std::string &outFolder, int apiPort,
                   int viewPort) {
    {
        ::hades::game::LockGuard guard(lock);
        requestsPath = state + "/service.json";
        requests = ServiceRequests::Load(requestsPath);
        scan = requests.Scan ? std::make_shared<::hades::pilot::scan::ScanProgress>() : nullptr;
    }
    StartHttp(apiPort, viewPort, viewer, outFolder);
}

bool TestStopping() { return program::parts::stopping; }
void SetTestStopping(bool value) { program::parts::stopping = value; }
bool TestHolding() { return holding; }
void SetTestHolding(bool value) { holding = value; }
void SetTestNextLogin(Time value) {
    ::hades::game::LockGuard guard(lock);
    nextLogin = value;
}

}  // namespace hades::pilot::service
