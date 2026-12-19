#include "scan_plan.hpp"

#include "artifact_trip.hpp"
#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "home_star.hpp"
#include "log.hpp"
#include "mining.hpp"
#include "rules.hpp"
#include "service_state.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace hades::pilot::scan {

namespace {

using namespace objects;

const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName CurrentSubtick{names::LogicSolarSystem, "m_currentSubtick"};
const game::MethodName SystemTick{names::LogicSolarSystem, "Tick", 0};
const game::MethodName CreateNewRandom{names::LogicSolarSystem, "CreateNewRandom", 0};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::FieldName AdjacentCellIndices{LogicHexGridMap, "AdjacentCellIndices"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanSectorQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanSectorR{LogicSectorScannerComponent, "m_sectorR"};
const game::FieldName TicksRemainingForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::MethodName FinishSectorReveal{LogicSectorScannerComponent, "FinishSectorReveal", 0};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName TablesInstance{LogicDataTables, "Instance"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::MethodName PremiumForTime{LogicGlobals, "GetNumPremiumCurrencyForTime", 1};
const game::ClassName LogicYellowStarSectorData{"Logic", "Logic", "LogicYellowStarSectorData"};
const game::MethodName GetSectorByName{LogicYellowStarSectorData, "GetSectorByName", 1};
const game::MethodName GetPlanetTypes{LogicYellowStarSectorData, "get_PlanetTypes", 0};
const game::FieldName NumBases{LogicYellowStarSectorData, "NumBases"};
const game::FieldName SectorBSAnomaly{LogicYellowStarSectorData, "BSAnomaly"};
const game::FieldName Weight{LogicYellowStarSectorData, "Weight"};
const game::FieldName MinScannerLevel{LogicYellowStarSectorData, "MinScannerLevel"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetName{LogicData, "get_Name", 0};
const game::ClassName UnlockSector{"Logic", "Logic", "LogicUnlockYellowStarSectorCommand"};
const game::MethodName UnlockTime{UnlockSector, "GetUnlockTime", 2};
const game::MethodName UnlockCost{UnlockSector, "GetCost", 2};
const game::MethodName AvailableScanner{UnlockSector, "GetAvailableScannerToRevealSector", 3};
const game::ClassName LogicSpaceBuildingData{"Logic", "Logic", "LogicSpaceBuildingData"};
const game::FieldName CanScanSectors{LogicSpaceBuildingData, "CanScanSectors"};
const game::MethodName RemainingBuildSeconds{LogicSpaceBuilding, "GetRemainingConstructionOrUpgradeTimeInSeconds", 0};
const game::MethodName FinishConstructionNow{LogicSpaceBuilding, "FinishConstructionNow", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName GetStoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecondField{LogicTime, "TicksPerSecond"};

constexpr int MaxInt = std::numeric_limits<int>::max();
constexpr double MaxDouble = std::numeric_limits<double>::max();
constexpr int MinerSpellMinutes[] = {10, 20, 30, 45, 60, 90, 120, 180};
// The forecast's pause between the brake's orders (the middle of BeforeOrder), as artifact_brake::Fly flies its rounds.
constexpr utc::Ticks BrakeForecastPause = artifact_brake::FlightPause;
// What a dry run shows beyond the timing's reach.
constexpr int ExtraRollsShown = 8;

int64_t PlayerId(Object *player) { return game::Run<int64_t>(GetPlayerId, player); }
Object *Grid(Object *system) { return HexGrid.Read<Object *>(system); }
Object *SectorAt(Object *system, int q, int r) { return game::Run<Object *>(GetSector, Grid(system), q, r); }
int Subtick(Object *system) { return CurrentSubtick.Read<int>(system); }

game::Refs AllSectors(Object *system) {
    auto *sectors = GridSectors.Read<game::List<Object *> *>(Grid(system));
    game::Refs all;
    for (int i = 0; sectors && i < sectors->size; i++) {
        if (sectors->items->m_Items[i]) all.push_back(sectors->items->m_Items[i]);
    }
    return all;
}

Object *YellowStarRow(int index) {
    auto *rows = YellowStarSectors.Read<game::List<Object *> *>(TablesInstance.Read<Object *>(nullptr));
    if (!rows || index < 0 || index >= rows->size) throw std::out_of_range("Index was out of range.");
    return rows->items->m_Items[index];
}

game::Refs YellowStarRows() {
    auto *rows = YellowStarSectors.Read<game::List<Object *> *>(TablesInstance.Read<Object *>(nullptr));
    game::Refs all;
    for (int i = 0; rows && i < rows->size; i++) all.push_back(rows->items->m_Items[i]);
    return all;
}

std::string NameOf(Object *data) {
    auto *name = game::Run<game::String *>(GetName, data);
    return name ? game::Text(name) : "";
}

int PlanetTypeCount(Object *row) {
    auto *types = game::CallVirtual<game::Array<game::String *> *>(row, GetPlanetTypes);
    return types ? (int)types->capacity : 0;
}

Object *ScannerComponent(Object *building) { return Component(building, LogicSectorScannerComponent); }

std::string Joined(const std::vector<std::string> &parts, const std::string &between) {
    std::string text;
    for (size_t i = 0; i < parts.size(); i++) text += (i ? between : "") + parts[i];
    return text;
}

// The revealed hex on a copy of the star after `rolls` rolls, its scan finished by `scanner`.
Object *RevealedCopy(Object *system, Object *scanner, Hex target, int rolls) {
    Object *copy = home_star::Copy(system);
    for (int i = 0; i < rolls; i++) game::Run<Object *>(CreateNewRandom, copy);
    Object *scan = ScannerComponent(StaticObject(copy, ObjectId(scanner)));
    ScanSectorQ.Write<int>(scan, target.first);
    ScanSectorR.Write<int>(scan, target.second);
    game::Run<void>(FinishSectorReveal, scan);
    return copy;
}

int MinOf(const std::vector<int> &values, int empty) {
    return values.empty() ? empty : *std::min_element(values.begin(), values.end());
}

}  // namespace

int TicksPerSecond() { return TicksPerSecondField.Read<int>(nullptr); }
int MarginTicks() { return 10 * TicksPerSecond(); }
int PreStartCheckTicks() { return 5 * TicksPerSecond(); }

int ScanPlan::ExpectedCounter(int tick) const {
    int count = 0;
    for (int roll : RollTicks) count += roll <= tick - Tick;
    return Counter + count;
}

ScanPlan PlanScanFinish(Object *system, Object *scanner, Hex target, bool started, int scanTicks, int waitTicks,
                        int budget, const std::optional<std::string> &want, std::optional<Vector2> toward,
                        std::optional<int> wantCounter, std::optional<double> keepDistance,
                        const std::optional<std::string> &keepResult, bool face, Object *miningPlayer,
                        int earliestStart, const Braking &brake, bool keepMining, bool smile) {
    int margin = MarginTicks();
    int ready = started ? 0 : earliestStart;
    int latestStart = started ? 0 : waitTicks;
    int horizon = latestStart + scanTicks;
    // A running scan draws at `horizon` itself, which is not one of the rolls counted.
    std::vector<int> rollTicks = ForecastRolls(system, horizon - 1, miningPlayer, brake, keepMining);
    // A scan of another hex reveals it once its scanner's count runs out, drawing its sector type then from the types
    // not yet used. The results below are drawn on the star as it is now, with that hex unrevealed, so they hold only
    // for a finish before that reveal.
    std::vector<int> others;
    for (Object *building : home_star::ScannersScanning(system)) {
        Object *other = ScannerComponent(building);
        if (ScanSectorQ.Read<int>(other) != target.first || ScanSectorR.Read<int>(other) != target.second) {
            others.push_back(TicksRemainingForScout.Read<int>(other));
        }
    }
    int otherReveal = MinOf(others, MaxInt);

    std::vector<ScanOption> options;
    for (int rolls = 0; rolls <= (int)rollTicks.size(); rolls++) {
        int earliest = (rolls == 0 ? 0 : rollTicks[rolls - 1]) + margin;
        int latest = rolls < (int)rollTicks.size() ? rollTicks[rolls] - margin : MaxInt;
        if (earliest > latest || earliest > horizon) continue;
        int finish;
        int crystals = 0;
        bool leftAlone = std::max(earliest, ready + scanTicks) <= std::min(latest, horizon);
        if (leftAlone) {
            // In the middle of its window where the scan's start allows; a window with no roll known after it, from
            // its start.
            int low = std::max(earliest, ready + scanTicks);
            finish =
                latest == MaxInt ? low : std::clamp(earliest + (latest - earliest) / 2, low, std::min(latest, horizon));
            // Started only once the last roll the result needs has come, when the window leaves room for the whole
            // scan after it.
            if (!started && rolls > 0) {
                int afterLastRoll = rollTicks[rolls - 1] + margin + scanTicks;
                if (afterLastRoll > finish && afterLastRoll <= std::min(latest, horizon)) finish = afterLastRoll;
            }
        } else {
            finish = std::min(latest, ready + scanTicks - 1);
            if (finish < std::max(earliest, ready)) continue;
            crystals = game::Run<int>(PremiumForTime, Globals(), (ready + scanTicks - finish) / TicksPerSecond());
            if (crystals > budget) continue;
        }
        if (finish > otherReveal - margin) continue;
        game::Handle copy(RevealedCopy(system, scanner, target, rolls));
        std::optional<int> start;
        if (!started) start = leftAlone ? finish - scanTicks : ready;
        std::optional<double> distance, faceScore;
        if (toward) distance = home_star::TargetDistance(copy.Get(), target.first, target.second, want, *toward);
        if (face) {
            faceScore = smile ? home_star::Smile(copy.Get(), target.first, target.second)
                              : home_star::Face(copy.Get(), target.first, target.second);
        }
        options.push_back({rolls, start, finish, leftAlone, crystals,
                           home_star::Revealed(copy.Get(), target.first, target.second),
                           HoldsWanted(copy.Get(), target, want), distance, faceScore});
    }
    ScanPlan plan;
    int counter = home_star::Counter(system);
    // --counter takes only a finish on that value, before the start and after it. Otherwise a started scan with no
    // plan kept keeps what it would become if left alone, and any finish as good as the planned one will do.
    std::optional<double> keep;
    if (started) {
        keep = keepDistance;
        if (!keep) {
            for (const ScanOption &option : options) {
                if (option.LeftAlone && option.HasWanted) {
                    keep = option.Distance;
                    break;
                }
            }
        }
    }
    plan.Chosen =
        ChooseScan(options, want, !started, wantCounter ? std::optional<int>(*wantCounter - counter) : std::nullopt,
                   keep, started ? keepResult : std::nullopt, face);
    plan.Options = std::move(options);
    plan.RollTicks = std::move(rollTicks);
    plan.Counter = counter;
    plan.Tick = Subtick(system);
    plan.Started = started;
    plan.Mining = miningPlayer && keepMining;
    plan.ScanTicks = scanTicks;
    plan.EarliestStart = ready;
    return plan;
}

namespace {
thread_local const std::atomic<bool> *planStop = nullptr;
}  // namespace

void SetPlanStop(const std::atomic<bool> *stop) { planStop = stop; }

std::vector<int> ForecastRolls(Object *system, int ticks, Object *miningPlayer, const Braking &brake, bool keepMining,
                               std::optional<utc::Time> from, int mineForTicks, int mineFields) {
    game::Handle run(home_star::Copy(system));
    std::optional<mining::MiningDuty> mining;
    if (miningPlayer) mining.emplace(mining::MiningDuty::Forecast(run.Get(), miningPlayer, keepMining));
    std::optional<std::set<int>> fieldsAtStart;
    if (mining && mineFields < MaxInt) fieldsAtStart = FieldIds(run.Get());
    std::optional<artifact_brake::Duty> braking;
    if (brake) {
        braking.emplace(
            brake->first, home_star::CopySender(run.Get(), brake->second), [] { return BrakeForecastPause; },
            [](const std::string &) {});
    }
    utc::Time start = from.value_or(utc::Now());
    int perSecond = TicksPerSecond();
    std::vector<int> rollTicks;
    for (int tick = 1; tick <= ticks; tick++) {
        if (planStop && planStop->load()) throw PlanStopped();
        int before = home_star::Counter(run.Get());
        game::Run<void>(SystemTick, run.Get());
        for (int roll = before; roll < home_star::Counter(run.Get()); roll++) rollTicks.push_back(tick);
        if (mining && tick == mineForTicks) mining->SetMore(false);
        if (fieldsAtStart && mining->More() && tick % perSecond == 0 &&
            MinedOut(run.Get(), *fieldsAtStart) >= mineFields) {
            mining->SetMore(false);
        }
        if (mining && tick % perSecond == 0) mining->Step(run.Get(), miningPlayer, utc::Seconds(tick / perSecond));
        if (braking && tick % perSecond == 0) {
            log::Quiet quiet;
            braking->Step(run.Get(), PlayerId(brake->second), utc::Seconds(tick / perSecond),
                          utc::AddSeconds(start, tick / (double)perSecond));
        }
    }
    return rollTicks;
}

ScanPlan PlanMinedTo(std::optional<int> target, const std::function<ScanPlan(bool)> &make) {
    if (!target) return make(true);
    int wanted = *target;
    std::vector<std::string> stoppedLines;
    ScanPlan stopped;
    {
        log::Hold hold(stoppedLines);
        stopped = make(false);
    }
    if (MinerStopBanks(stopped, wanted)) {
        for (const std::string &line : stoppedLines) log::Line(line);
        return stopped;
    }
    std::vector<std::string> minedLines;
    ScanPlan mined;
    {
        log::Hold hold(minedLines);
        mined = make(true);
    }
    if (MinerStopBanks(mined, wanted)) {
        mined.MiningToTarget = true;
        log::Line("stopped now, the Miner leaves counter " + std::to_string(wanted) +
                  " too late; it keeps at work until the counter reaches it in time without it, and the finish is "
                  "chosen then");
        return mined;
    }
    for (const std::string &line : minedLines) log::Line(line);
    return mined;
}

// On `plan`'s rolls the counter is at `target` or past it by the finish of the running scan left alone, or before the
// start by the earliest finish a scan could have plus MinerStopSlack.
bool MinerStopBanks(const ScanPlan &plan, int target) {
    int slack = (int)std::chrono::duration_cast<std::chrono::seconds>(MinerStopSlack).count();
    int by = plan.Started ? plan.ScanTicks : plan.EarliestStart + plan.ScanTicks + slack * TicksPerSecond();
    int count = 0;
    for (int roll : plan.RollTicks) count += roll < by;
    return plan.Counter + count >= target;
}

std::optional<ScanOption> ChooseScan(std::vector<ScanOption> options, const std::optional<std::string> &want,
                                     bool strict, std::optional<int> wantRolls, std::optional<double> keepDistance,
                                     const std::optional<std::string> &keepResult, bool face) {
    if (options.empty()) return std::nullopt;
    // --counter: only a finish on that counter value, which always gives the same result.
    if (wantRolls) {
        std::vector<ScanOption> onCounter;
        for (const ScanOption &option : options) {
            if (option.Rolls == *wantRolls) onCounter.push_back(option);
        }
        if (onCounter.empty()) {
            log::Line(strict ? "no reachable finish on the counter asked for; not starting"
                             : "no reachable finish on the counter asked for");
            if (strict) return std::nullopt;
        } else {
            options = std::move(onCounter);
        }
    }
    std::vector<ScanOption> candidates;
    for (const ScanOption &option : options) {
        if (option.HasWanted) candidates.push_back(option);
    }
    if (candidates.empty()) {
        // A want of null holds everywhere (HoldsWanted), so this names one.
        std::string label = WantLabel(want.value_or(""));
        log::Line(strict ? "no reachable result holds " + label + "; not starting"
                         : "no reachable result holds " + label);
        if (strict) return std::nullopt;
        candidates = options;
    }
    if (!strict) {
        auto cheapest = [](std::vector<ScanOption> pool) -> std::optional<ScanOption> {
            std::stable_sort(pool.begin(), pool.end(), [](const ScanOption &a, const ScanOption &b) {
                if (a.Crystals != b.Crystals) return a.Crystals < b.Crystals;
                double da = a.Distance.value_or(MaxDouble), db = b.Distance.value_or(MaxDouble);
                if (da != db) return da < db;
                int la = a.LeftAlone ? 0 : 1, lb = b.LeftAlone ? 0 : 1;
                if (la != lb) return la < lb;
                return a.FinishTick > b.FinishTick;
            });
            if (pool.empty()) return std::nullopt;
            return pool[0];
        };
        if (keepResult && want != std::optional<std::string>(EmptySector)) {
            std::vector<ScanOption> same;
            for (const ScanOption &option : options) {
                if (option.Result == *keepResult) same.push_back(option);
            }
            if (auto exactly = cheapest(same)) return exactly;
            log::Line("the result the scan was started for is out of reach");
        }
        std::vector<ScanOption> asPlanned;
        if (keepDistance) {
            for (const ScanOption &option : candidates) {
                if (option.Distance && *option.Distance <= *keepDistance + DistanceTolerance)
                    asPlanned.push_back(option);
            }
        }
        return cheapest(asPlanned.empty() ? candidates : asPlanned);
    }
    return RankScans(candidates, face)[0];
}

std::vector<ScanOption> RankScans(const std::vector<ScanOption> &options, bool face) {
    if (options.empty()) return {};
    double nearest = MaxDouble;
    bool anyWanted = std::any_of(options.begin(), options.end(), [](const ScanOption &o) { return o.HasWanted; });
    for (const ScanOption &option : options) {
        if (!anyWanted || option.HasWanted) nearest = std::min(nearest, option.Distance.value_or(MaxDouble));
    }
    double band = face ? FaceBand : DistanceTolerance;
    auto level = [&](const ScanOption &option) { return option.Distance.value_or(MaxDouble) <= nearest + band; };
    std::vector<ScanOption> ranked = options;
    std::stable_sort(ranked.begin(), ranked.end(), [&](const ScanOption &a, const ScanOption &b) {
        int wa = a.HasWanted ? 0 : 1, wb = b.HasWanted ? 0 : 1;
        if (wa != wb) return wa < wb;
        bool la = level(a), lb = level(b);
        if (la != lb) return la;
        double ka = la ? 0 : a.Distance.value_or(MaxDouble), kb = lb ? 0 : b.Distance.value_or(MaxDouble);
        if (ka != kb) return ka < kb;
        double fa = face ? a.Face.value_or(MaxDouble) : 0, fb = face ? b.Face.value_or(MaxDouble) : 0;
        if (fa != fb) return fa < fb;
        if (a.Crystals != b.Crystals) return a.Crystals < b.Crystals;
        int aa = a.LeftAlone ? 0 : 1, ab = b.LeftAlone ? 0 : 1;
        if (aa != ab) return aa < ab;
        return a.FinishTick < b.FinishTick;
    });
    return ranked;
}

bool HoldsWanted(Object *system, Hex target, const std::optional<std::string> &want) {
    if (!want) return true;
    if (*want != EmptySector) {
        for (Object *planet : home_star::Planets(system, target.first, target.second)) {
            if (DataName(planet) == *want) return true;
        }
        return false;
    }
    Object *sector = SectorAt(system, target.first, target.second);
    Object *row = YellowStarRow(SectorDataIndex.Read<int>(sector));
    return PlanetTypeCount(row) == 0 && NumBases.Read<int>(row) == 0 && !SectorBSAnomaly.Read<bool>(row);
}

std::string WantLabel(const std::string &want) { return want == EmptySector ? "an empty sector" : want; }

bool WindowClosesBeforeAFinish(const ScanPlan &plan, int wanted) {
    int rolls = wanted - plan.Counter;
    return rolls >= 0 && rolls < (int)plan.RollTicks.size() &&
           plan.RollTicks[rolls] - MarginTicks() < plan.EarliestStart + plan.ScanTicks;
}

int MinedOut(Object *system, const std::set<int> &before) {
    std::set<int> now = FieldIds(system);
    int kept = 0;
    for (int id : now) kept += before.count(id) > 0;
    return (int)before.size() - kept;
}

std::set<int> FieldIds(Object *system) {
    std::set<int> ids;
    for (Object *sector : AllSectors(system)) {
        for (Object *field : SortedValues(SortedAsteroidFields.Read<Object *>(sector))) ids.insert(ObjectId(field));
    }
    return ids;
}

std::pair<int, int> ScanTimeAndCost(Object *system, Object *sector, Object *beingBuilt) {
    Object *star = system;
    Object *at = sector;
    game::Handle copy;
    if (beingBuilt) {
        copy = game::Handle(home_star::Copy(system));
        star = copy.Get();
        game::Run<void>(FinishConstructionNow, StaticObject(star, ObjectId(beingBuilt)));
        at = SectorAt(star, SectorQ.Read<int>(sector), SectorR.Read<int>(sector));
    }
    return {game::RunStatic<int>(UnlockTime, at, star) * TicksPerSecond(), game::RunStatic<int>(UnlockCost, at, star)};
}

std::pair<game::Ref, std::optional<std::string>> AlongsideStart(Object *system, Object *player, Hex beside, Hex target,
                                                                const std::optional<std::string> &ownResult,
                                                                std::optional<int> ownFinishTicks, bool ownStarted,
                                                                int ownCost) {
    int besideHex = home_star::Number(beside.first, beside.second);
    if (!ownResult || !ownFinishTicks) return {nullptr, std::string("this scan has no plan yet")};
    int ownFinish = *ownFinishTicks;
    std::string typeName = ownResult->substr(0, ownResult->find(','));
    Object *ownType = game::RunStatic<Object *>(GetSectorByName, game::NewString(typeName));
    if (!ownType) return {nullptr, "the planned result " + *ownResult + " names no sector type"};
    std::set<int> used = home_star::SectorsInUse(system);
    used.insert(DataIndex(ownType));
    game::Refs left;
    for (Object *data : YellowStarRows()) {
        if (used.count(DataIndex(data))) continue;
        if (Weight.Read<int>(data) >= 100) {
            left = {data};
            break;
        }
        if (left.empty() || MinScannerLevel.Read<int>(left[0]) == MinScannerLevel.Read<int>(data)) left.push_back(data);
    }
    bool settled = !left.empty();
    for (Object *data : left) {
        settled &= !(PlanetTypeCount(data) > 0 || NumBases.Read<int>(data) > 0 || SectorBSAnomaly.Read<bool>(data));
    }
    if (!settled) {
        std::vector<std::string> names;
        for (Object *data : left) names.push_back(NameOf(data));
        return {nullptr, "after this scan, hex " + std::to_string(besideHex) + " could still become " +
                             Joined(names, " or ") + ", not only an empty sector"};
    }
    Object *sector = SectorAt(system, beside.first, beside.second);
    Object *scanner = game::RunStatic<Object *>(AvailableScanner, system, PlayerId(player), sector);
    if (!scanner) return {nullptr, "no idle scanner next to hex " + std::to_string(besideHex)};
    Object *scannerAt = game::Run<Object *>(GetClosestCell, Grid(system), Position(scanner));
    int sq = SectorQ.Read<int>(scannerAt), sr = SectorR.Read<int>(scannerAt);
    if (!ownStarted &&
        std::max(std::abs(sq - target.first),
                 std::max(std::abs(sr - target.second), std::abs(sq + sr - target.first - target.second))) == 1) {
        return {nullptr, "its scanner in hex " + std::to_string(home_star::Number(sq, sr)) + " is next to hex " +
                             std::to_string(home_star::Number(target.first, target.second)) +
                             ", so this scan's start would wait for it"};
    }
    int perSecond = TicksPerSecond();
    int revealTicks = game::RunStatic<int>(UnlockTime, sector, system) * perSecond;
    int marginSeconds = (int)std::chrono::duration_cast<std::chrono::seconds>(AlongsideMargin).count();
    int margin = marginSeconds * perSecond;
    if (revealTicks < ownFinish + margin) {
        return {nullptr, "it would reveal " + std::to_string(revealTicks / perSecond / 60) + " min from now, not " +
                             dotnet::Whole(marginSeconds / 60.0) + " min after this scan's planned finish " +
                             std::to_string(ownFinish / perSecond / 60) + " min from now"};
    }
    int need = game::RunStatic<int>(UnlockCost, sector, system) + (ownStarted ? 0 : ownCost);
    int stored = StoredCredits(player);
    if (stored < need) {
        return {nullptr, std::to_string(stored) + " credits of the " + std::to_string(need) + " both scans need"};
    }
    return {scanner, std::nullopt};
}

namespace {

std::vector<Vector2> Adjacent() {
    auto *steps = AdjacentCellIndices.Read<game::Array<Vector2> *>(nullptr);
    std::vector<Vector2> all;
    for (size_t i = 0; steps && i < steps->capacity; i++) all.push_back(steps->m_Items[i]);
    return all;
}

}  // namespace

Object *BusyScannerNextTo(Object *system, int64_t playerId, Object *sector) {
    int q = SectorQ.Read<int>(sector), r = SectorR.Read<int>(sector);
    for (Vector2 step : Adjacent()) {
        Object *next = SectorAt(system, q + step.x, r + step.y);
        if (!next) continue;
        for (Object *building : SortedValues(SortedBuildings.Read<Object *>(next))) {
            if (!building || Owner(building) != playerId) continue;
            Object *scan = ScannerComponent(building);
            if (scan && TicksRemainingForScout.Read<int>(scan) >= 0) return building;
        }
    }
    return nullptr;
}

std::optional<std::pair<game::Ref, int>> ScannerBeingBuilt(Object *system, int64_t playerId, Object *sector) {
    int q = SectorQ.Read<int>(sector), r = SectorR.Read<int>(sector);
    for (Vector2 step : Adjacent()) {
        Object *next = SectorAt(system, q + step.x, r + step.y);
        if (!next) continue;
        for (Object *building : SortedValues(SortedBuildings.Read<Object *>(next))) {
            if (!building || Owner(building) != playerId || !IsUnderConstruction(building)) continue;
            Object *data = Data(building);
            if (data && game::IsA(data, LogicSpaceBuildingData) && CanScanSectors.Read<bool>(data)) {
                return std::pair{building, game::Run<int>(RemainingBuildSeconds, building)};
            }
        }
    }
    return std::nullopt;
}

std::optional<std::string> ArtifactsBlockStart(Object *system, Object *player, bool allowed, bool fetching) {
    auto waiting = artifact_trip::OnHolders(system, PlayerId(player));
    if (allowed || waiting.empty()) return std::nullopt;
    std::optional<std::string> why = fetching
                                         ? artifact_trip::WhyNotAllTaken(system, player)
                                         : std::optional<std::string>("shipments are off, and trips fly with them");
    if (!why) return std::nullopt;
    bool one = waiting.size() == 1;
    std::vector<std::string> where;
    for (auto &[holder, artifact] : waiting) where.push_back(ShipmentRun::Describe(system, holder));
    return std::to_string(waiting.size()) + " artifact" + (one ? "" : "s") + " " + (one ? "waits" : "wait") + " on " +
           Joined(where, ", ") +
           ", and a planet holding one, or with a moon holding one, skips its counter rolls; picking one up during "
           "the scan would add rolls the plan did not count. Trips cannot take " +
           (one ? "it" : "them") + " to the research station: " + *why + ". Make room for " + (one ? "it" : "them") +
           ", or pass --allow-planet-artifacts yes";
}

// The room the free levers give a running scan, for the dashboard's Scan steering panel: the counters at its finish,
// `finishTicks` from `now`, that the strategic artifact's brake and the Miner can still bring, each worked out on a
// copy of the star as the plan's forecast is (ForecastRolls). The counters are those left after the reveal's own roll.
// - A brake under way: its pickup moved to now (or the park called off, before it), or to a minute after each of its
//   planets' firings up to a minute before the finish: sooner gives rolls back, later takes more out. Until: a minute
//   before the first firing the change treats differently.
// - No brake under way: a new brake for each surplus up to `span`. Until: the latest its park round can start.
// - With `mining` and the Miner stopped in the plan: the Miner kept at work from now for each of MinerSpellMinutes,
//   then to the finish. Until: past the next RoomRefresh.
// Of the options on one counter, the brake keeps the one with the latest Until and the Miner its shortest spell.
std::vector<LeverOption> SteerRoom(Object *system, Object *player, int finishTicks, int counter,
                                   const std::optional<artifact_brake::Plan> &brake, bool mining, bool minerAtWork,
                                   int span, utc::Time now) {
    int perSecond = TicksPerSecond();
    utc::Ticks around = artifact_brake::AroundFiring;
    auto at = [&](int ticks) { return utc::AddSeconds(now, ticks / (double)perSecond); };
    Object *miners = mining ? player : nullptr;
    auto atFinish = [&](const std::optional<artifact_brake::Plan> &plan, bool keepMining, int mineFor = MaxInt) {
        Braking braked = plan ? Braking(std::pair{*plan, player}) : std::nullopt;
        std::vector<int> rolls =
            ForecastRolls(system, finishTicks, miners, braked, keepMining && miners != nullptr, now, mineFor);
        int count = 0;
        for (int roll : rolls) count += roll < finishTicks;
        return counter + count;
    };
    int alone = atFinish(brake, minerAtWork);
    std::vector<LeverOption> options;
    game::Refs brakePlanets;
    if (brake) {
        for (const auto &park : brake->Parks) {
            Object *planet = StaticObject(system, park.PlanetId);
            if (planet && game::IsA(planet, LogicPlanet)) brakePlanets.push_back(planet);
        }
    }
    if (brake && brakePlanets.size() == brake->Parks.size()) {
        int aroundSeconds = (int)std::chrono::duration_cast<std::chrono::seconds>(around).count();
        std::set<int> firingTicks;
        for (Object *planet : brakePlanets) {
            for (int tick : artifact_brake::Firings(planet, finishTicks - aroundSeconds * perSecond))
                firingTicks.insert(tick);
        }
        std::vector<utc::Time> firings;
        for (int tick : firingTicks) firings.push_back(at(tick));
        bool parked = false;
        for (const auto &park : brake->Parks) {
            Object *holder = StaticObject(system, park.PlanetId);
            auto *jobs = holder ? TradeJobs(holder) : nullptr;
            for (int i = 0; jobs && i < jobs->size; i++)
                parked |= ShipmentUid(jobs->items->m_Items[i]) == park.ArtifactUid;
        }
        std::vector<utc::Time> pickups{now};
        for (utc::Time firing : firings) pickups.push_back(firing + around);
        bool one = brake->Parks.size() == 1;
        std::string them = one ? "the artifact" : "the artifacts";
        for (utc::Time pickup : pickups) {
            bool sooner = pickup < brake->PickupAt;
            std::optional<utc::Time> differs;
            for (utc::Time firing : firings) {
                if (sooner ? firing > pickup && firing < brake->PickupAt
                           : firing > brake->PickupAt && firing < pickup) {
                    differs = firing;
                    break;
                }
            }
            if (!differs) continue;
            std::optional<artifact_brake::Plan> changed;
            if (parked || pickup > brake->ParkBy) {
                changed = *brake;
                changed->PickupAt = pickup;
            }
            int reached = atFinish(changed, minerAtWork);
            if (reached != alone) {
                options.push_back({reached, LeverBrake,
                                   !sooner    ? "keep " + them + " on longer"
                                   : !changed ? std::string("call the brake off")
                                              : "pick " + them + " up sooner",
                                   *differs - around});
            }
        }
    } else if (!brake) {
        for (int surplus = 1; surplus <= span; surplus++) {
            std::optional<artifact_brake::Plan> parking =
                artifact_brake::Choose(system, player, surplus, finishTicks, now);
            if (!parking) continue;
            int reached = atFinish(parking, minerAtWork);
            if (reached < alone) {
                options.push_back({reached, LeverBrake,
                                   parking->Parks.size() == 1
                                       ? std::string("park the artifact")
                                       : "park " + std::to_string(parking->Parks.size()) + " level 1 artifacts",
                                   parking->StartBy});
            }
        }
    }
    if (mining && !minerAtWork) {
        std::vector<int> spells(std::begin(MinerSpellMinutes), std::end(MinerSpellMinutes));
        spells.push_back(MaxInt);
        for (int minutes : spells) {
            int spell = minutes == MaxInt ? finishTicks : std::min(finishTicks, minutes * 60 * perSecond);
            int reached = atFinish(brake, true, spell);
            if (reached > alone) {
                options.push_back({reached, LeverMiner,
                                   spell >= finishTicks
                                       ? std::string("keep the Miner at work to the finish")
                                       : "keep the Miner at work for " + std::to_string(minutes) + " min",
                                   now + RoomRefresh + RoomRefresh});
            }
            if (spell >= finishTicks) break;
        }
    }
    // GroupBy (Counter, Lever) in first-seen order: the Miner's first, the brake's latest Until (the first on a tie).
    std::vector<LeverOption> grouped;
    for (const LeverOption &option : options) {
        auto same = std::find_if(grouped.begin(), grouped.end(), [&](const LeverOption &kept) {
            return kept.Counter == option.Counter && kept.Lever == option.Lever;
        });
        if (same == grouped.end()) {
            grouped.push_back(option);
        } else if (option.Lever != LeverMiner && option.Until > same->Until) {
            *same = option;
        }
    }
    std::stable_sort(grouped.begin(), grouped.end(),
                     [](const LeverOption &a, const LeverOption &b) { return a.Counter < b.Counter; });
    return grouped;
}

void LogPlan(const ScanPlan &plan, const std::optional<std::string> &towardLabel) {
    utc::Time planned = utc::Now();
    int perSecond = TicksPerSecond();
    auto at = [&](int ticks) {
        return utc::HourMinuteSecond(utc::AddSeconds(planned, ticks / (double)perSecond)) + "Z";
    };
    log::Line("plan from counter " + std::to_string(plan.Counter) + (plan.Mining ? " with the Miner at work" : "") +
              ": " + std::to_string(plan.RollTicks.size()) + " rolls ahead" +
              (plan.RollTicks.empty() ? "" : ", the first at " + at(plan.RollTicks[0])));
    if (plan.Options.empty()) log::Line("  no way to finish the scan within the budget");
    for (const ScanOption &option : plan.Options) {
        std::string start = option.StartTick ? "start " + at(*option.StartTick) + ", " : "";
        std::string how = option.LeftAlone ? std::string("finishes by itself")
                                           : "sped up for " + std::to_string(option.Crystals) + " crystals";
        std::string distance =
            option.Distance ? ", " + dotnet::Whole(*option.Distance) + " from " + towardLabel.value_or("") : "";
        std::string faceScore = option.Face ? ", face " + dotnet::Whole(*option.Face) : "";
        log::Line(std::string("  ") + (plan.Chosen && option == *plan.Chosen ? "*" : " ") + " finish " +
                  at(option.FinishTick) + " after " + std::to_string(option.Rolls) + " rolls: " + start + how +
                  distance + faceScore + ": " + option.Result);
    }
}

void LogExtraRolls(Object *system, Object *scanner, Hex target, const ScanPlan &plan, std::optional<Vector2> toward,
                   const std::optional<std::string> &towardLabel) {
    if (plan.Options.empty()) return;
    int most = plan.Options[0].Rolls, least = plan.Options[0].Rolls;
    for (const ScanOption &option : plan.Options) {
        most = std::max(most, option.Rolls);
        least = std::min(least, option.Rolls);
    }
    log::Line("beyond the timing's reach (" + std::to_string(least) + " to " + std::to_string(most) +
              " rolls), each extra roll before the finish would give:");
    for (int extra = 1; extra <= ExtraRollsShown; extra++) {
        game::Handle copy(RevealedCopy(system, scanner, target, most + extra));
        std::optional<double> distance;
        if (toward)
            distance = home_star::TargetDistance(copy.Get(), target.first, target.second, std::nullopt, *toward);
        log::Line("    " + std::to_string(most + extra) + " rolls" +
                  (distance ? ", " + dotnet::Whole(*distance) + " from " + towardLabel.value_or("") : "") + ": " +
                  home_star::Revealed(copy.Get(), target.first, target.second));
    }
}

// ---- ScanProgress ---------------------------------------------------------------------------------------------------

std::vector<utc::Time> ScanProgress::Actions() const {
    std::vector<utc::Time> actions;
    if (StartAt) actions.push_back(*StartAt);
    if (Brake) {
        actions.push_back(Brake->StartBy);
        actions.push_back(Brake->PickupAt);
    }
    return actions;
}

std::optional<utc::Time> ScanProgress::ActionAt(utc::Time now) const {
    std::optional<utc::Time> next;
    for (utc::Time at : Actions()) {
        if (at > now && (!next || at < *next)) next = at;
    }
    return next;
}

void ScanProgress::Note(const ScanPlan &plan, int now) {
    utc::Time at = utc::Now();
    int perSecond = TicksPerSecond();
    auto seconds = [&](int ticks) { return (ticks - (now - plan.Tick)) / (double)perSecond; };
    RollsAt.clear();
    for (int roll : plan.RollTicks) {
        utc::Time time = utc::AddSeconds(at, seconds(roll));
        if (time > at) RollsAt.push_back(time);
    }
    FinishAt = plan.Chosen ? std::optional(utc::AddSeconds(at, seconds(plan.Chosen->FinishTick))) : std::nullopt;
    StartAt = plan.Started || !plan.Chosen || !plan.Chosen->StartTick
                  ? std::nullopt
                  : std::optional(utc::AddSeconds(at, seconds(*plan.Chosen->StartTick)));
    NotedAt = at;
    CounterAtNote = plan.ExpectedCounter(now);
    PlannedCounter = plan.Chosen ? std::optional(plan.Counter + plan.Chosen->Rolls) : std::nullopt;
    ScanTime = plan.Started ? std::nullopt : std::optional(utc::Seconds(plan.ScanTicks / (double)perSecond));
    NaturalFinish = plan.Started ? std::optional(utc::AddSeconds(at, seconds(plan.ScanTicks))) : std::nullopt;
    EarliestStart = plan.Started ? std::nullopt : std::optional(utc::AddSeconds(at, seconds(plan.EarliestStart)));
}

std::vector<ScanProgress::Window> ScanProgress::Windows(int span) const {
    std::vector<Window> rows;
    if (!PlannedCounter) return rows;
    int planned = *PlannedCounter;
    for (int offset = -span; offset <= span; offset++) {
        int rolls = planned + offset - CounterAtNote;
        if (rolls < 0 || rolls > (int)RollsAt.size()) continue;
        rows.push_back({offset, planned + offset, rolls == 0 ? NotedAt : RollsAt[rolls - 1],
                        rolls < (int)RollsAt.size() ? std::optional(RollsAt[rolls]) : std::nullopt});
    }
    return rows;
}

std::optional<std::vector<std::optional<int>>> ScanProgress::ReachAround(utc::Time now,
                                                                         const std::function<int(int)> &crystalsFor,
                                                                         int span) const {
    if (!PlannedCounter) return std::nullopt;
    int planned = *PlannedCounter;
    // TimeSpan.FromSeconds(MarginTicks / TicksPerSecond): whole milliseconds on .NET before 7, exact ticks since.
    utc::Ticks margin = utc::Seconds(MarginTicks() / (double)TicksPerSecond());
    std::vector<std::optional<int>> reach(2 * span + 1);
    for (int offset = -span; offset <= span; offset++) {
        int rolls = planned + offset - CounterAtNote;
        if (rolls < 0 || rolls > (int)RollsAt.size()) continue;
        utc::Time opens = (rolls == 0 ? NotedAt : RollsAt[rolls - 1]) + margin;
        std::optional<utc::Time> closes =
            rolls < (int)RollsAt.size() ? std::optional(RollsAt[rolls] - margin) : std::nullopt;
        auto beforeClose = [&](utc::Time time) { return !closes || time <= *closes; };
        utc::Time from = opens > now ? opens : now;
        if (!beforeClose(from)) continue;
        utc::Time naturalFinish;
        if (NaturalFinish) {
            naturalFinish = *NaturalFinish;
        } else if (ScanTime) {
            // Not started: it starts from now on, and not before its scanner is ready.
            utc::Time startFrom = EarliestStart && *EarliestStart > now ? *EarliestStart : now;
            if (startFrom > from) from = startFrom;
            if (!beforeClose(from)) continue;
            if (beforeClose(startFrom + *ScanTime)) {
                reach[offset + span] = 0;
                continue;
            }
            naturalFinish = startFrom + *ScanTime;
        } else {
            continue;
        }
        if (naturalFinish >= from && beforeClose(naturalFinish)) {
            reach[offset + span] = 0;
            continue;
        }
        if (naturalFinish < from) continue;
        double late = std::chrono::duration<double>(naturalFinish - *closes).count();
        int crystals = crystalsFor((int)std::ceil(late));
        reach[offset + span] = crystals > MaxSpeedUpCrystals ? std::nullopt
                               : crystals > Crystals         ? std::optional(NotEnoughCrystals)
                                                             : std::optional(crystals);
    }
    if (!NaturalFinish && Credits < ScanCost) {
        for (auto &entry : reach) entry = entry ? std::optional(NeedsCredits) : std::nullopt;
    }
    return reach;
}

std::optional<std::vector<std::optional<int>>> ScanProgress::ReachWithLevers(utc::Time now,
                                                                             const std::function<int(int)> &crystalsFor,
                                                                             int span) const {
    auto reach = ReachAround(now, crystalsFor, span);
    if (!reach || !PlannedCounter) return reach;
    int planned = *PlannedCounter;
    auto can = [&](const char *lever, int counter) {
        return std::any_of(Levers.begin(), Levers.end(), [&](const LeverOption &option) {
            return option.Lever == lever && option.Counter == counter && option.Until > now;
        });
    };
    for (int offset = -span; offset <= span; offset++) {
        auto &entry = (*reach)[offset + span];
        if (entry != std::optional<int>(0)) {
            entry = can(LeverBrake, planned + offset)   ? std::optional(ByBrake)
                    : can(LeverMiner, planned + offset) ? std::optional(ByMiner)
                                                        : entry;
        }
    }
    return reach;
}

std::optional<ScanProgress::Room> ScanProgress::LeverRoom(utc::Time now) const {
    if (!LeversAt || !PlannedCounter) return std::nullopt;
    int planned = *PlannedCounter;
    auto most = [&](const char *lever, int sign) {
        int best = 0;
        bool any = false;
        for (const LeverOption &option : Levers) {
            if (option.Until <= now || option.Lever != lever) continue;
            int rolls = sign * (option.Counter - planned);
            if (rolls > 0) {
                best = any ? std::max(best, rolls) : rolls;
                any = true;
            }
        }
        return any ? best : 0;
    };
    return Room{most(LeverBrake, -1), most(LeverBrake, 1), most(LeverMiner, 1)};
}

std::vector<std::pair<int, LeverOption>> ScanProgress::LeversAround(utc::Time now, int span) const {
    std::vector<std::pair<int, LeverOption>> around;
    if (!PlannedCounter) return around;
    int planned = *PlannedCounter;
    for (const LeverOption &option : Levers) {
        if (option.Until > now && std::abs(option.Counter - planned) <= span) {
            around.push_back({option.Counter - planned, option});
        }
    }
    return around;
}

// ---- The brake in the state folder --------------------------------------------------------------------------------

std::string BrakeJson(const artifact_brake::Plan &brake) {
    service::Json parks = service::Json::array();
    for (const auto &park : brake.Parks) {
        service::Json one;
        one["PlanetId"] = park.PlanetId;
        one["ArtifactUid"] = park.ArtifactUid;
        one["Firings"] = park.Firings;
        parks.push_back(one);
    }
    service::Json json;
    json["TransportId"] = brake.TransportId;
    json["Parks"] = parks;
    json["ParkBy"] = utc::Iso(brake.ParkBy);
    json["PickupAt"] = utc::Iso(brake.PickupAt);
    json["StartBy"] = utc::Iso(brake.StartBy);
    json["Firings"] = brake.Firings();
    return json.dump();
}

std::optional<artifact_brake::Plan> BrakeFromJson(const std::string &text) {
    service::Json json = service::Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;
    try {
        artifact_brake::Plan brake;
        brake.TransportId = json.value("TransportId", 0);
        if (json.contains("Parks") && json["Parks"].is_array()) {
            for (const auto &park : json["Parks"]) {
                brake.Parks.push_back(
                    {park.value("PlanetId", 0), park.value("ArtifactUid", 0), park.value("Firings", 0)});
            }
        }
        auto time = [&](const char *name) {
            if (!json.contains(name)) return utc::Time{};
            auto parsed = utc::ParseIso(json[name].get<std::string>());
            if (!parsed) throw std::invalid_argument("not a date");
            return *parsed;
        };
        brake.ParkBy = time("ParkBy");
        brake.PickupAt = time("PickupAt");
        brake.StartBy = time("StartBy");
        return brake;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void StartBrake(const std::string &state, ScanProgress &progress, const artifact_brake::Plan &brake) {
    progress.Brake = brake;
    shipment_plan::reserved::Add(brake.TransportId);
    std::ofstream file(state + "/" + BrakeFile, std::ios::trunc);
    file << BrakeJson(brake);
    if (!file) throw std::runtime_error(std::string("could not write ") + BrakeFile);
}

void EndBrake(const std::string &state, ScanProgress &progress) {
    if (progress.Brake) shipment_plan::reserved::Remove(progress.Brake->TransportId);
    progress.Brake.reset();
    std::error_code ignored;
    std::filesystem::remove(state + "/" + BrakeFile, ignored);
}

std::optional<artifact_brake::Plan> LoadBrake(const std::string &state) {
    std::ifstream file(state + "/" + BrakeFile);
    if (!file) return std::nullopt;
    std::stringstream text;
    text << file.rdbuf();
    return BrakeFromJson(text.str());
}

// ---- Holds ----------------------------------------------------------------------------------------------------------

// The user's rule: an artifact that lands on one of the account's holders goes to the research station before
// anything else. Its planet gets its counter rolls back once the artifact is aboard, so a plan made while a trip is
// about to fetch it counts those rolls lost. While the shipment duty will fetch one (ShipmentDuty::WillFetch, asked
// when the artifacts waiting change and every RecheckEvery), Step says to hold planning. The hold ends once no
// artifact waits, once no trip can take those waiting with the duty idle, or once FetchWait has passed; artifacts
// given up on are never held for again.
bool FetchHold::Step(Object *system, Object *player, ShipmentDuty *shipping, utc::Time now) {
    constexpr utc::Ticks RecheckEvery = utc::Seconds(5);
    std::vector<std::pair<game::Ref, game::Ref>> waiting;
    if (shipping) {
        for (auto &item : artifact_trip::OnHolders(system, PlayerId(player))) {
            if ((!strategic_artifact::Is(item.second) || shipment_plan::reserved::Count() == 0) &&
                !givenUp_.count(ShipmentUid(item.second))) {
                waiting.push_back(item);
            }
        }
    }
    if (waiting.empty()) {
        if (since_) log::Line("no artifact waits on the planets or moons now: planning");
        since_.reset();
        seen_.reset();
        return false;
    }
    std::vector<std::string> places;
    for (auto &[holder, artifact] : waiting) {
        std::string place = ShipmentRun::Describe(system, holder);
        if (std::find(places.begin(), places.end(), place) == places.end()) places.push_back(place);
    }
    std::string where = Joined(places, ", ");
    std::set<int> uids;
    for (auto &[holder, artifact] : waiting) uids.insert(ShipmentUid(artifact));
    if (!seen_ || uids != *seen_ || now - checkedAt_ >= RecheckEvery) {
        seen_ = uids;
        checkedAt_ = now;
        bool coming = shipping->WillFetch(system, player);
        if (!since_ && coming) {
            since_ = now;
            log::Line("an artifact waits on " + where +
                      ": a trip takes it to the research station first, and the plan waits until it is aboard");
        } else if (!coming && !shipping->Busy()) {
            GiveUp(waiting, since_ ? std::optional<std::string>("no trip can take the artifact on " + where +
                                                                " now: planning with it there")
                                   : std::nullopt);
            return false;
        }
    }
    if (!since_) return false;
    if (now - *since_ >= FetchWait) {
        GiveUp(waiting, "the artifact on " + where + " is still there after " +
                            dotnet::Whole(std::chrono::duration<double, std::ratio<60>>(FetchWait).count()) +
                            " min: planning with it there");
        return false;
    }
    return true;
}

void FetchHold::GiveUp(const std::vector<std::pair<game::Ref, game::Ref>> &waiting,
                       const std::optional<std::string> &line) {
    if (line) log::Line(*line);
    for (auto &[holder, artifact] : waiting) givenUp_.insert(ShipmentUid(artifact));
    since_.reset();
}

bool PlanWait::Hold(bool due, bool busy, utc::Time now) {
    if (!due || !busy) {
        since_.reset();
        over_ = false;
        return false;
    }
    if (!since_) {
        since_ = now;
        log::Line("a plan is due: it waits for the shipment work under way");
    }
    if (now - *since_ < HoldLimit) return true;
    if (!over_) {
        log::Line("the shipment work is still under way after " +
                  dotnet::Whole(std::chrono::duration<double, std::ratio<60>>(HoldLimit).count()) +
                  " min: planning now");
        over_ = true;
    }
    return false;
}

void RollFreeze::Surprise(const std::string &why, utc::Time now, mining::MiningDuty *mining) {
    until_ = now + Grace;
    why_ = why;
    if (mining) mining->SetMore(false);
    log::Line("surprise: " + why + "; the Miner is held stopped until " + utc::HourMinute(*until_) +
              "Z, and the plan is made again then");
}

bool RollFreeze::Ended(utc::Time now) {
    if (!until_ || now < *until_) return false;
    until_.reset();
    why_.reset();
    return true;
}

std::optional<bool> SteerMiner(bool requestMining, const ScanPlan &plan, mining::MiningDuty *mining,
                               std::optional<bool> atWork, std::optional<int> target, RollFreeze &freeze) {
    if (!requestMining) return atWork;
    utc::Time now = utc::Now();
    if (plan.Mining && atWork == std::optional<bool>(false)) {
        freeze.Surprise("the plan now needs the Miner the last plan had stopped", now, mining);
    }
    bool held = plan.Mining && freeze.Holds(now);
    if (std::optional<bool>(plan.Mining) != atWork && target) {
        std::string steerTo = std::to_string(*target);
        log::Line(plan.Mining ? "the counter falls short of " + steerTo + " by the finish with the Miner stopped: " +
                                    (held ? "the Miner is needed, but the surprise hold keeps it stopped until " +
                                                utc::HourMinute(*freeze.Until()) + "Z"
                                          : std::string("the Miner keeps at work"))
                              : "the counter reaches " + steerTo +
                                    " by the finish with the Miner stopped now: stopping the Miner" +
                                    (mining ? "" : " (not in a dry run)"));
    }
    if (mining) mining->SetMore(plan.Mining && !held);
    return plan.Mining;
}

}  // namespace hades::pilot::scan
