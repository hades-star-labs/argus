// `scan --state <folder> --out <folder> --hex <1-36> [--want <planet type>|empty] [--toward <hex>[,<hex>...]|<planet
// type>|star] [--wait <minutes>] [--max-crystals <n>] [--counter <n>] [--face yes|smile] [--shipments yes] [--mining
// yes] [--allow-planet-artifacts yes] [--dry-run yes]`: the scan job's logins (ScanSector and ScanConnection). Each
// login plans the scan of the hex from a copy of the live star (scan_plan.cpp), starts it when the plan says, keeps the
// plan's counter with the free levers (the strategic artifact's brake, the Miner) and, when the counter leaves the
// plan, plans again and spends crystals within the budget to keep the planned result. It stays until the hex is
// revealed, flying shipment runs and collecting research meanwhile when asked.
//
// Results: 0 the hex revealed as planned (or a dry run's plan made), 1 a failure, 2 a request it cannot carry out, 3
// the hex revealed otherwise than planned.
#pragma once

#include "callbacks.hpp"
#include "scan_plan.hpp"

#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hades::pilot::scan {

struct ScanRequest {
    int Hex = 0;
    scan::Hex Target;
    std::optional<std::string> Want;
    std::optional<std::vector<std::string>> Toward;
    std::optional<std::string> TowardPlanet;
    std::vector<scan::Hex> TowardCells;
    std::optional<std::string> TowardLabel;
    int WaitMinutes = 0;
    int MaxCrystals = 0;
    bool DryRun = false;
    bool Shipments = false;
    std::optional<int> WantCounter;
    bool Face = false;
    bool AllowPlanetArtifacts = false;
    bool Mining = false;
    std::optional<int> Alongside;
    bool Smile = false;
    // How many of a dry run's best finishes to write: CandidatesShown when 0.
    int Candidates = 0;
};

// progress: the caller's, when it needs to know how the scan went (the service).
int ScanSector(const std::string &state, const std::string &outFolder, int hex, const std::optional<std::string> &want,
               const std::optional<std::vector<std::string>> &toward, int waitMinutes, int maxCrystals, bool dryRun,
               bool shipments, std::optional<int> wantCounter, bool face, bool allowPlanetArtifacts,
               Callbacks &callbacks, ScanProgress *progress = nullptr, bool mining = false,
               std::optional<int> alongsideHex = std::nullopt, bool smile = false, int candidates = 0);

// Dry runs: the best `count` finishes (CandidatesShown when 0) in RankScans order, each written to `folder` as the home
// star viewer's document of the star just after it (home_view.cpp), with index.json describing them, so they can be
// drawn with the game's art. Times are as LogPlan gives them, from now.
void WriteCandidates(Object *system, Object *player, Object *scanner, scan::Hex target, const ScanPlan &plan, bool face,
                     const std::string &folder, int count = 0);

}  // namespace hades::pilot::scan
