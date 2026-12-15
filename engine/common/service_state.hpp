// What the service (service.hpp) has been asked, and when it holds the account (tooling/watcher/ServiceState.cs).
#pragma once

#include "utc.hpp"

#include <json.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::service {

using utc::Ticks;
using utc::Time;
using Json = nlohmann::ordered_json;

// Asteroid sectors mining leaves to fill for a scan's speed-ups, to start with (MineJob.cs DefaultReserve).
inline constexpr int DefaultReserve = 2;

// A scan as `watch.sh scan` asks for it; tooling/watcher/ScanJob.cs says what each option does.
struct ScanSettings {
    int Hex = 0;
    std::optional<std::string> Want;
    std::optional<std::vector<std::string>> Toward;
    int Wait = 0;
    int MaxCrystals = 0;
    std::optional<int> Counter;
    bool Face = false;
    // With Face, faces scored by HomeStar.Smile rather than HomeStar.Face (--face smile). A bool beside Face, not a new
    // type for Face: a saved requests file whose Face no longer parses fails to load, and Load then falls back to the
    // defaults, duties included.
    bool Smile = false;
    bool AllowPlanetArtifacts = false;
    // The Miner kept at work through the scan (--mining yes).
    bool Mining = false;
    bool DryRun = false;
    // A hex the scan job also starts a scan of, beside its own (--alongside).
    std::optional<int> Alongside;
};

// As System.Text.Json writes and reads it with the service's options: camelCase names, nulls left out, and a value
// of the wrong type refused (std::invalid_argument).
Json ToJson(const ScanSettings &settings);
ScanSettings ScanSettingsFrom(const Json &json);

// Kept in <state>/service.json, rewritten whole on every change and read at start, so a restarted service carries on.
struct ServiceRequests {
    std::optional<ScanSettings> Scan;
    bool Mining = true;
    bool Shipments = true;
    bool Drones = true;
    bool Research = true;
    int Reserve = DefaultReserve;
    std::optional<Time> PausedUntil;
    // When the next visit is due, so a restart keeps to the hour rather than visiting at once.
    std::optional<Time> NextVisit;
    // Watch the corporation's Quantum Star until then (qs_watch), with no home visits; a scan comes first.
    std::optional<Time> QuantumUntil;
    // The corporation's next (or current) flare-up as last read from the Quantum Star's timers, and when they were
    // read (policy::FlarePeekDue).
    std::optional<Time> FlareStart;
    std::optional<Time> FlareEnd;
    std::optional<Time> FlareReadAt;

    // A file that cannot be read gives the defaults, so a damaged one never keeps the service down.
    static ServiceRequests Load(const std::string &path);
    // Written beside and moved over, so a crash mid-write leaves the old file.
    void Save(const std::string &path) const;
};

Json ToJson(const ServiceRequests &requests);
ServiceRequests ServiceRequestsFrom(const Json &json);

// The service's JSON as its C# twin writes it (ServiceRequests.Json): indented by two spaces.
std::string Text(const Json &json);

// When the service holds the account (the user's rules of 17 November 2026), as functions of the clock.
namespace policy {

inline const Ticks RollLead = utc::Minutes(5);
inline const Ticks RevealLead = utc::Minutes(15);
inline const Ticks UpdateMargin = utc::Minutes(10);
// Back NoPlanReturn from now during a scan with no roll, start or finish known, such as one taken before its first
// plan.
inline const Ticks NoPlanReturn = utc::Minutes(15);

// During a scan with the account taken (by the phone, or a pause): back 5 minutes before the next planned roll or the
// planned start, or 15 before the finish, whichever comes first; now, when that is already past; NoPlanReturn from now
// with none of them known.
Time ScanReturn(const std::vector<Time> &rollsAt, std::optional<Time> finishAt, Time now,
                std::optional<Time> startAt = std::nullopt);

// The stretches from now to the finish when the phone can hold the account for at least `shortest`: one opening now
// and one just after each planned roll or action, each closing when ScanReturn would bring the service back.
std::vector<std::pair<Time, Time>> PhoneWindows(const std::vector<Time> &points, std::optional<Time> finishAt,
                                                Time now, Ticks shortest);

// A pause asked for until `until`; during a scan it ends early, in time for the next roll or the finish.
Time PauseEnd(Time until, bool scanning, const std::vector<Time> &rollsAt, std::optional<Time> finishAt, Time now,
              std::optional<Time> startAt = std::nullopt);

// The next visit outside a scan: the regular one, or sooner when research finishes, so it is collected and an
// artifact waiting on a transport can take the slot.
Time NextVisit(Time now, Ticks regular, std::optional<Time> researchDone);

// Whether a restart now would miss nothing: no planned roll within UpdateMargin.
bool SafeToRestart(const std::vector<Time> &rollsAt, Time now);

// When the service next logs in, as its loop takes it: never while idle or logged in; at the end of an update's hold;
// after a pause, at the later of its end and the planned login; otherwise at the planned login.
std::optional<Time> NextLogin(bool idle, bool inGame, bool holding, Time holdUntil, std::optional<Time> pausedUntil,
                              Time planned, Time now);

// The flare-up schedule (docs/llm/active/plan-qs-metrics.md, the user's rules of 15 December 2026): before a
// flare-up the home star is left empty, then the service watches the Quantum Star through it with no home visits.
inline const Ticks FlareLength = utc::Minutes(24 * 60);
// From then before the start, home visits give the Miner no new program.
inline const Ticks FlarePrepLead = utc::Minutes(120);
// The last home visit starts no later than this before the start, so waiting shipments go and the transports are idle.
inline const Ticks FlareLastVisit = utc::Minutes(45);
// The watch begins this long before the start, to be in the star when it reveals.
inline const Ticks FlareWatchLead = utc::Minutes(5);
// How long past the end the watch may run, in case the timer read was early.
inline const Ticks FlareWatchMargin = utc::Minutes(15);

// When the Quantum Star's timers should be read again: now with none read, or none read since the last flare-up
// ended; while it is under way, never (the watch reads them); otherwise 12 h after the last read while the start is
// over 36 h away, 3 h within 36 h, 1 h within 6 h, since players can rush the start earlier.
std::optional<Time> FlarePeekDue(std::optional<Time> start, std::optional<Time> end, std::optional<Time> readAt, Time now);
// The timers as read: a flare-up under way (ticksToConceal above 0) ends then and began a day before; otherwise the
// next begins at ticksToReveal and lasts FlareLength.
std::pair<Time, Time> FlareFromTimers(int ticksToReveal, int ticksToConceal, Time now);
// Within FlarePrepLead of the start and before the watch begins.
bool InFlarePrep(std::optional<Time> start, Time now);
// From FlareWatchLead before the start to the end.
bool FlareWatchDue(std::optional<Time> start, std::optional<Time> end, Time now);
// The next home visit in the run-up: the regular one, or FlareLastVisit before the start when that comes first and is
// still ahead; never later than the watch's start.
Time FlareNextVisit(Time regular, std::optional<Time> start, Time now);

}  // namespace policy

}  // namespace hades::watcher::service
