// A scan as the service asks for it, and the scan's rules the pilot's steering signal (service.cpp) needs. The
// service's requests and its other rules are argus-service's (internal/state, internal/scheduler).
#pragma once

#include "utc.hpp"

#include <json.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::pilot::service {

using utc::Ticks;
using utc::Time;
using Json = nlohmann::ordered_json;

// Asteroid sectors mining leaves to fill for a scan's speed-ups, to start with.
inline constexpr int DefaultReserve = 2;

// A scan as the API's POST /api/scan asks for it; scan_job.hpp says what each option does.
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
    // How many of a dry run's best finishes to write, or 0 for scan::CandidatesShown (--candidates).
    int Candidates = 0;
};

// As System.Text.Json writes and reads it with the service's options: camelCase names, nulls left out, and a value
// of the wrong type refused (std::invalid_argument).
Json ToJson(const ScanSettings &settings);
ScanSettings ScanSettingsFrom(const Json &json);

// The service's JSON as argus-service writes it: indented by two spaces.
std::string Text(const Json &json);

// When the service comes back for a scan, as functions of the clock (internal/scheduler/policy.go has the same).
namespace policy {

inline const Ticks RollLead = utc::Minutes(5);
inline const Ticks RevealLead = utc::Minutes(15);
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
std::vector<std::pair<Time, Time>> PhoneWindows(const std::vector<Time> &points, std::optional<Time> finishAt, Time now,
                                                Ticks shortest);

}  // namespace policy

}  // namespace hades::pilot::service
