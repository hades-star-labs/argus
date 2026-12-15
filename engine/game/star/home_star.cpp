#include "home_star.hpp"

#include <memory>

#include "dotnet_format.hpp"
#include "game_names.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace hades::watcher::home_star {

namespace {

int Ring(int q, int r) { return std::max(std::abs(q), std::max(std::abs(r), std::abs(q + r))); }

const std::vector<std::pair<int, int>> &Numbered() {
    static const std::vector<std::pair<int, int>> cells = [] {
        std::vector<std::pair<int, int>> found;
        for (int q = -3; q <= 3; q++) {
            for (int r = -3; r <= 3; r++) {
                int ring = Ring(q, r);
                if (ring >= 1 && ring <= 3) found.emplace_back(q, r);
            }
        }
        auto clockwise = [](std::pair<int, int> cell) {
            double x = 1.5 * cell.first;
            double up = std::sqrt(3.0) / 2 * cell.first + std::sqrt(3.0) * cell.second;
            return std::fmod(std::atan2(x, up) + 2 * M_PI, 2 * M_PI);
        };
        std::stable_sort(found.begin(), found.end(), [&](auto a, auto b) {
            int ringA = Ring(a.first, a.second), ringB = Ring(b.first, b.second);
            if (ringA != ringB) return ringA < ringB;
            return clockwise(a) < clockwise(b);
        });
        return found;
    }();
    return cells;
}

}  // namespace

int Number(int q, int r) {
    const auto &cells = Numbered();
    auto found = std::find(cells.begin(), cells.end(), std::pair{q, r});
    return found == cells.end() ? 0 : (int)(found - cells.begin()) + 1;
}

std::optional<std::pair<int, int>> Cell(int number) {
    const auto &cells = Numbered();
    if (number < 1 || number > (int)cells.size()) return std::nullopt;
    return cells[number - 1];
}

namespace {

using namespace objects;

const game::FieldName RandomCounter{names::LogicSolarSystem, "m_planetGenerationSeed"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName BSAnomalyField{names::LogicSolarSystem, "BSAnomaly"};
const game::FieldName CurrentSubtickField{names::LogicSolarSystem, "m_currentSubtick"};
const game::FieldName ListenerField{names::LogicSolarSystem, "Listener"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName Sectors{LogicHexGridMap, "Sectors"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::MethodName GetSectorsInUse{LogicHexGridMap, "GetSectorsInUse", 0};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::FieldName SortedPlanetsAndMoons{LogicSector, "SortedPlanetsAndMoons"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName TicksRemainingForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName TablesInstance{LogicDataTables, "Instance"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetName{LogicData, "get_Name", 0};
const game::ClassName LogicYellowStarSectorData{"Logic", "Logic", "LogicYellowStarSectorData"};
const game::MethodName GetPlanetTypes{LogicYellowStarSectorData, "get_PlanetTypes", 0};
const game::FieldName NumBases{LogicYellowStarSectorData, "NumBases"};
const game::FieldName SectorBSAnomaly{LogicYellowStarSectorData, "BSAnomaly"};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName GetPlanetData{LogicPlanet, "getPlanetData", 0};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::ClassName FlatBufferBuilder{"Logic", "FlatBuffers", "FlatBufferBuilder"};
const game::MethodName NewBuilder{FlatBufferBuilder, ".ctor", {"System.Int32"}};
const game::ClassName ByteBuffer{"Logic", "FlatBuffers", "ByteBuffer"};
const game::MethodName NewByteBuffer{ByteBuffer, ".ctor", {"System.Byte[]"}};
const game::ClassName FlatBufferHelper{"Logic", "Logic.Utils", "FlatBufferHelper"};
const game::MethodName GetArrayFromFB{FlatBufferHelper, "GetArrayFromFB", 2};
const game::MethodName SaveToFB{names::LogicSolarSystem, "SaveToFB", 2};
const game::MethodName NewSolarSystem{names::LogicSolarSystem, ".ctor", {"System.Int64"}};
const game::MethodName LoadFromFB{names::LogicSolarSystem, "LoadFromFB", {"FlatBuffers.ByteBuffer"}};
const game::ClassName LogicSolarSystemListener{"Logic", "Logic", "LogicSolarSystemListener"};
const game::MethodName NewListener{LogicSolarSystemListener, ".ctor", 0};

Object *Grid(Object *system) { return HexGrid.Read<Object *>(system); }

Object *SectorAt(Object *system, int q, int r) { return game::Run<Object *>(GetSector, Grid(system), q, r); }

Hex HexOf(Object *sector) { return {SectorQ.Read<int>(sector), SectorR.Read<int>(sector)}; }

Vector2 Centre(Object *system, Object *sector) { return game::Run<Vector2>(GetCenterPosition, sector, Grid(system)); }

Vector2 Minus(Vector2 a, Vector2 b) { return {a.x - b.x, a.y - b.y}; }

double Length(Vector2 vector) { return std::sqrt((double)vector.x * vector.x + (double)vector.y * vector.y); }

std::string Name(Object *data) {
    auto *name = game::Run<game::String *>(GetName, data);
    return name ? game::Text(name) : "";
}

std::string PlanetType(Object *planet) { return Name(game::Run<Object *>(GetPlanetData, planet)); }

Object *ClosestSector(Object *system, Vector2 position) {
    return game::Run<Object *>(GetClosestCell, Grid(system), position);
}

// The angles of the hex's asteroid fields from its centre, in degrees clockwise from straight up; none when the hex is
// missing or holds a planet.
std::optional<std::vector<double>> FieldAngles(Object *system, int q, int r) {
    Object *sector = SectorAt(system, q, r);
    if (!sector || !Planets(system, q, r).empty()) return std::nullopt;
    Vector2 centre = Centre(system, sector);
    std::vector<double> angles;
    for (Object *field : SortedValues(SortedAsteroidFields.Read<Object *>(sector))) {
        Vector2 offset = Minus(Position(field), centre);
        angles.push_back(std::atan2((double)offset.x, (double)offset.y) * 180 / M_PI);
    }
    return angles;
}

constexpr double EyeNearest = 20, EyeFurthest = 60, EyeGap = 40;
constexpr double SmileClear = 75, SmileSpan = 120, SmileHole = 50, SmileOffCentre = 20, SmileEyesNearest = 55,
                 SmileEyesFurthest = 120, SmileTilt = 60;

}  // namespace

std::set<int> SectorsInUse(Object *system) {
    Object *set = game::Run<Object *>(GetSectorsInUse, Grid(system));
    if (!set) throw std::invalid_argument("the star has no set of sectors in use");
    std::vector<int> values = game::IntHashSetValues(set);
    std::set<int> used(values.begin(), values.end());
    return used;
}

int Counter(Object *system) { return RandomCounter.Read<int>(system); }

game::Refs ScannersScanning(Object *system) {
    auto *sectors = Sectors.Read<game::List<Object *> *>(Grid(system));
    game::Refs scanning;
    for (int i = 0; sectors && i < sectors->size; i++) {
        Object *sector = sectors->items->m_Items[i];
        if (!sector) continue;
        for (Object *building : SortedValues(SortedBuildings.Read<Object *>(sector))) {
            Object *scanner = Component(building, LogicSectorScannerComponent);
            if (scanner && TicksRemainingForScout.Read<int>(scanner) >= 0) scanning.push_back(building);
        }
    }
    return scanning;
}

std::string SectorType(Object *sector) {
    int index = SectorDataIndex.Read<int>(sector);
    if (index < 0) return "unexplored";
    auto *rows = YellowStarSectors.Read<game::List<Object *> *>(TablesInstance.Read<Object *>(nullptr));
    if (!rows || index >= rows->size) throw std::out_of_range("no sector table row " + std::to_string(index));
    Object *data = rows->items->m_Items[index];
    auto *types = game::CallVirtual<game::Array<game::String *> *>(data, GetPlanetTypes);
    std::string planets;
    if (!types || types->capacity == 0) {
        planets = "no planet";
    } else {
        for (size_t i = 0; i < types->capacity; i++) {
            if (i > 0) planets += " and ";
            planets += types->m_Items[i] ? game::Text(types->m_Items[i]) : "";
        }
    }
    int bases = NumBases.Read<int>(data);
    return Name(data) + ", " + planets + (bases > 0 ? ", " + std::to_string(bases) + " Cerberus base" : "") +
           (SectorBSAnomaly.Read<bool>(data) ? ", Blue Star anomaly" : "");
}

game::Refs Planets(Object *system, int q, int r) {
    Object *sector = SectorAt(system, q, r);
    if (!sector) throw std::invalid_argument("no sector at " + std::to_string(q) + ", " + std::to_string(r));
    game::Refs planets;
    for (Object *body : SortedValues(SortedPlanetsAndMoons.Read<Object *>(sector))) {
        if (game::IsA(body, LogicPlanet)) planets.push_back(body);
    }
    return planets;
}

std::optional<Vector2> Toward(Object *system, int q, int r, const std::vector<Hex> &hexes) {
    auto centre = [&](Hex cell) { return Centre(system, SectorAt(system, cell.first, cell.second)); };
    if (hexes.size() == 1) return centre(hexes[0]);
    if (hexes.size() >= 3) {
        int64_t x = 0, y = 0;
        for (Hex cell : hexes) {
            x += centre(cell).x;
            y += centre(cell).y;
        }
        return Vector2{(int)(x / (int64_t)hexes.size()), (int)(y / (int64_t)hexes.size())};
    }
    auto touch = [](Hex a, Hex b) { return Ring(a.first - b.first, a.second - b.second) == 1; };
    if (hexes.size() != 2 || !touch(hexes[0], hexes[1]) || !touch(hexes[0], {q, r}) || !touch(hexes[1], {q, r})) {
        return std::nullopt;
    }
    Vector2 a = centre({q, r}), b = centre(hexes[0]), c = centre(hexes[1]);
    Vector2 sum{a.x + b.x + c.x, a.y + b.y + c.y};
    return Vector2{sum.x / 3, sum.y / 3};
}

std::optional<Vector2> PlanetPosition(Object *system, const std::string &planetType) {
    for (Object *item : StaticObjects(system)) {
        if (game::IsA(item, LogicPlanet) && PlanetType(item) == planetType) return Position(item);
    }
    return std::nullopt;
}

std::optional<Vector2> AnomalyIn(Object *system, int q, int r) {
    Object *anomaly = BSAnomalyField.Read<Object *>(system);
    if (!anomaly) return std::nullopt;
    Object *at = ClosestSector(system, Position(anomaly));
    if (!at) throw std::invalid_argument("no sector near the Blue Star anomaly");
    return HexOf(at) == Hex{q, r} ? std::optional(Position(anomaly)) : std::nullopt;
}

std::optional<Vector2> BaseIn(Object *system, int q, int r) {
    for (Object *item : StaticObjects(system)) {
        if (!game::IsA(item, LogicCerberusStation)) continue;
        Vector2 position = Position(item);
        Object *at = ClosestSector(system, position);
        if (at && HexOf(at) == Hex{q, r}) return position;
    }
    return std::nullopt;
}

std::optional<double> TargetDistance(Object *system, int q, int r, const std::optional<std::string> &planetType,
                                     Vector2 target) {
    std::optional<double> nearest;
    for (Object *planet : Planets(system, q, r)) {
        if (planetType && PlanetType(planet) != *planetType) continue;
        double distance = Length(Minus(Position(planet), target));
        if (!nearest || distance < *nearest) nearest = distance;
    }
    if (nearest) return nearest;
    std::optional<Vector2> other = AnomalyIn(system, q, r);
    if (!other) other = BaseIn(system, q, r);
    return other ? std::optional(Length(Minus(*other, target))) : std::nullopt;
}

std::string Revealed(Object *system, int q, int r) {
    Object *sector = SectorAt(system, q, r);
    if (!sector) throw std::invalid_argument("no sector at " + std::to_string(q) + ", " + std::to_string(r));
    Vector2 centre = Centre(system, sector);
    auto place = [&](Vector2 position) {
        Vector2 offset = Minus(position, centre);
        return dotnet::Whole(Length(offset)) + " at " +
               dotnet::Whole(std::atan2((double)offset.y, (double)offset.x) * 180 / M_PI) + " degrees";
    };
    std::string text = SectorType(sector);
    for (Object *planet : Planets(system, q, r)) text += "; " + PlanetType(planet) + " " + place(Position(planet));
    if (auto spot = AnomalyIn(system, q, r)) text += "; Blue Star anomaly " + place(*spot);
    if (auto spot = BaseIn(system, q, r)) text += "; Cerberus base " + place(*spot);
    game::Refs fields = SortedValues(SortedAsteroidFields.Read<Object *>(sector));
    if (!fields.empty()) text += "; first asteroid " + place(Position(fields[0]));
    return text;
}

std::optional<double> Face(Object *system, int q, int r) {
    auto angles = FieldAngles(system, q, r);
    return angles ? FaceScore(*angles) : std::nullopt;
}

std::optional<double> FaceScore(const std::vector<double> &angles) {
    if (angles.size() < 5) return std::nullopt;
    auto wrap = [](double degrees) { return std::fmod(std::fmod(degrees + 180, 360) + 360, 360) - 180; };
    auto outside = [](double value, double low, double high) {
        return value < low ? low - value : value > high ? value - high : 0;
    };
    std::optional<double> best;
    for (size_t i = 0; i < angles.size(); i++) {
        for (size_t j = i + 1; j < angles.size(); j++) {
            double left = std::min(wrap(angles[i]), wrap(angles[j]));
            double right = std::max(wrap(angles[i]), wrap(angles[j]));
            if (left >= 0 || right <= 0) continue;
            double eyes = outside(-left, EyeNearest, EyeFurthest) + outside(right, EyeNearest, EyeFurthest) +
                          0.5 * std::fabs(left + right);
            std::vector<double> mouth;
            for (size_t k = 0; k < angles.size(); k++) {
                if (k != i && k != j) mouth.push_back(wrap(angles[k] - 180));
            }
            std::stable_sort(mouth.begin(), mouth.end());
            double width = std::clamp(30.0 + 20 * (double)mouth.size(), 100.0, 160.0);
            double spread = 0;
            for (size_t k = 0; k < mouth.size(); k++) {
                spread += std::fabs(mouth[k] - (-width / 2 + width * (double)k / (double)(mouth.size() - 1)));
            }
            spread /= (double)mouth.size();
            double crowded = 0;
            for (double eye : {left, right}) {
                double nearest = 0;
                for (size_t k = 0; k < mouth.size(); k++) {
                    double gap = std::fabs(wrap(eye - (mouth[k] + 180)));
                    if (k == 0 || gap < nearest) nearest = gap;
                }
                crowded += std::max(0.0, EyeGap - nearest);
            }
            double score = eyes + spread + crowded;
            if (!best || score < *best) best = score;
        }
    }
    return best;
}

std::optional<double> Smile(Object *system, int q, int r) {
    auto angles = FieldAngles(system, q, r);
    return angles ? SmileScore(*angles) : std::nullopt;
}

std::optional<double> SmileScore(const std::vector<double> &angles) {
    if (angles.size() < 5) return std::nullopt;
    auto turn = [](double degrees) { return std::fmod(std::fmod(degrees, 360) + 360, 360); };
    std::vector<double> sorted;
    for (double angle : angles) sorted.push_back(turn(angle));
    std::stable_sort(sorted.begin(), sorted.end());
    size_t count = sorted.size();
    std::optional<double> best;
    for (size_t i = 0; i < count; i++) {
        double firstEye = sorted[i], secondEye = sorted[(i + 1) % count];
        double eyeGap = turn(secondEye - firstEye);
        double up = turn(firstEye + eyeGap / 2);
        if (std::min(up, 360 - up) > SmileTilt) continue;
        std::vector<double> mouth;
        for (size_t k = i + 2; k < i + count; k++) mouth.push_back(sorted[k % count]);
        double clearAfter = turn(mouth.front() - secondEye), clearBefore = turn(firstEye - mouth.back());
        double span = 360 - eyeGap - clearAfter - clearBefore;
        double hole = 0;
        for (size_t k = 0; k + 1 < mouth.size(); k++) {
            double gap = turn(mouth[k + 1] - mouth[k]);
            if (k == 0 || gap > hole) hole = gap;
        }
        double score = std::max(0.0, SmileClear - clearAfter) + std::max(0.0, SmileClear - clearBefore) +
                       std::max(0.0, span - SmileSpan) + std::max(0.0, hole - SmileHole) +
                       std::max(0.0, std::fabs(clearAfter - clearBefore) / 2 - SmileOffCentre) +
                       std::max(0.0, SmileEyesNearest - eyeGap) + std::max(0.0, eyeGap - SmileEyesFurthest);
        if (!best || score < *best) best = score;
    }
    return best;
}

Object *Copy(Object *system) {
    Object *builder = FlatBufferBuilder.Get().CreateNewInstance();
    game::Run<void>(NewBuilder, builder, 32768);
    game::Run<void>(SaveToFB, system, builder, true);
    game::ByteArray *saved = nullptr;
    game::RunStatic<void>(GetArrayFromFB, builder, &saved);
    Object *copy = names::LogicSolarSystem.Get().CreateNewInstance();
    game::Run<void>(NewSolarSystem, copy, names::SolarSystemId.Read<int64_t>(system));
    Object *buffer = ByteBuffer.Get().CreateNewInstance();
    game::Run<void>(NewByteBuffer, buffer, saved);
    game::Run<void>(LoadFromFB, copy, buffer);
    CurrentSubtickField.Write(copy, names::CurrentSubtick(system));
    Object *listener = LogicSolarSystemListener.Get().CreateNewInstance();
    game::Run<void>(NewListener, listener);
    ListenerField.Write(copy, listener);
    return copy;
}

std::function<bool(Object *command)> CopySender(Object *copy, Object *player) {
    static const game::FieldName PlayerIdField{names::LogicCommand, "m_playerId"};
    static const game::FieldName SkipSystemValidation{names::LogicCommand, "SkipSolarSystemValidationOnClient"};
    static const game::MethodName ServerInit{names::LogicCommand, "ServerInit", 1};
    static const game::MethodName GetCommandManager{names::LogicSolarSystem, "get_CommandManager", 0};
    static const game::ClassName LogicCommandManager{"Logic", "Logic", "LogicCommandManager"};
    static const game::MethodName ScheduleCommand{LogicCommandManager, "ScheduleCommand", 2};
    static const game::MethodName GetCurrentSubtick{names::LogicSolarSystem, "get_CurrentSubtick", 0};
    static const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
    // Held by handles: the sender outlives this call (in a duty, through many ticks), and the collector may move both.
    auto heldCopy = std::make_shared<game::Handle>(copy), heldPlayer = std::make_shared<game::Handle>(player);
    return [heldCopy, heldPlayer](Object *command) {
        Object *copy = heldCopy->Get(), *player = heldPlayer->Get();
        int64_t playerId = game::Run<int64_t>(GetPlayerId, player);
        PlayerIdField.Write<int64_t>(command, playerId);
        if (!objects::IsValidForPlayer(command, player) ||
            (!SkipSystemValidation.Read<bool>(command) && !objects::IsValidForSolarSystem(command, copy, playerId))) {
            return false;
        }
        game::CallVirtual<void>(command, ServerInit, player);
        Object *manager = game::Run<Object *>(GetCommandManager, copy);
        game::Run<void>(ScheduleCommand, manager, command, game::Run<int>(GetCurrentSubtick, copy) + 1);
        return true;
    };
}

}  // namespace hades::watcher::home_star
