#include "scan_job.hpp"

#include "artifact_brake.hpp"
#include "artifact_trip.hpp"
#include "aside.hpp"
#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "home_live.hpp"
#include "home_star.hpp"
#include "home_view.hpp"
#include "mining.hpp"
#include "pace.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "replay.hpp"
#include "research_duty.hpp"
#include "session.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"
#include "tap.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <atomic>
#include <memory>
#include <random>
#include <thread>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

// The hexes a scan plan weighed, each written as a home star document for the viewer (scan_job.hpp).
namespace hades::pilot::scan {

namespace {

namespace fs = std::filesystem;
using namespace objects;
using namespace std::chrono_literals;
using service::Json;
using utc::Ticks;

const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::MethodName CreateNewRandom{names::LogicSolarSystem, "CreateNewRandom", 0};
const game::MethodName GetCurrentSubtick{names::LogicSolarSystem, "get_CurrentSubtick", 0};
const game::FieldName OwnerPlayerIdField{names::LogicSolarSystem, "OwnerPlayerId"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanSectorQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanSectorR{LogicSectorScannerComponent, "m_sectorR"};
const game::MethodName FinishSectorReveal{LogicSectorScannerComponent, "FinishSectorReveal", 0};
const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};

Object *SectorAt(Object *system, int q, int r) {
    return game::Run<Object *>(GetSector, HexGrid.Read<Object *>(system), q, r);
}
Object *Scanning(Object *building) { return Component(building, LogicSectorScannerComponent); }
int Subtick(Object *system) { return game::Run<int>(GetCurrentSubtick, system); }

std::string IsoSeconds(utc::Time time) {
    std::string text = utc::Iso(time).substr(0, 19);
    return text + "Z";
}

}  // namespace

void WriteCandidates(Object *system, Object *player, Object *scanner, scan::Hex target, const ScanPlan &plan, bool face,
                     const std::string &folder, int count) {
    std::vector<ScanOption> ranked = RankScans(plan.Options, face);
    size_t shown = count > 0 ? (size_t)count : (size_t)CandidatesShown;
    if (ranked.size() > shown) ranked.resize(shown);
    if (ranked.empty()) return;
    fs::create_directories(folder);
    utc::Time planned = utc::Now();
    int64_t written = utc::UnixMilliseconds(utc::Now());
    Object *grid = HexGrid.Read<Object *>(system);
    Vector2 centre = game::Run<Vector2>(GetCenterPosition, SectorAt(system, target.first, target.second), grid);
    Json index = Json::array();
    for (int rank = 1; rank <= (int)ranked.size(); rank++) {
        const ScanOption &option = ranked[rank - 1];
        game::Handle copy(home_star::Copy(system));
        for (int i = 0; i < option.Rolls; i++) game::Run<Object *>(CreateNewRandom, copy.Get());
        Object *scan = Scanning(StaticObject(copy.Get(), ObjectId(scanner)));
        ScanSectorQ.Write<int>(scan, target.first);
        ScanSectorR.Write<int>(scan, target.second);
        game::Run<void>(FinishSectorReveal, scan);
        int64_t viewer = player ? names::PlayerId(player) : OwnerPlayerIdField.Read<int64_t>(copy.Get());
        std::optional<std::string> name;
        if (player) {
            static const game::FieldName PlayerName{names::LogicPlayer, "Name"};
            if (auto *text = PlayerName.Read<game::String *>(player)) name = game::Text(text);
        }
        replay::Recorder replay(copy.Get(), Subtick(copy.Get()), viewer, name);
        replay.Sample();
        char file[16];
        std::snprintf(file, sizeof file, "%02d.json", rank);
        {
            std::ofstream out(fs::path(folder) / file, std::ios::binary | std::ios::trunc);
            out << home_view::Document(false, written, "candidate",
                                       {"candidate " + std::to_string(rank) + ": " + option.Result}, copy.Get(), player,
                                       replay, names::SolarSystemId.Read<int64_t>(copy.Get()));
        }
        index.push_back({{"rank", rank},
                         {"file", file},
                         {"chosen", plan.Chosen && option == *plan.Chosen},
                         {"counter", plan.Counter + option.Rolls},
                         {"rolls", option.Rolls},
                         {"start", option.StartTick ? Json(IsoSeconds(utc::AddSeconds(
                                                          planned, *option.StartTick / (double)TicksPerSecond())))
                                                    : Json()},
                         {"finish", IsoSeconds(utc::AddSeconds(planned, option.FinishTick / (double)TicksPerSecond()))},
                         {"leftAlone", option.LeftAlone},
                         {"crystals", option.Crystals},
                         {"distance", option.Distance ? Json(*option.Distance) : Json()},
                         {"face", option.Face ? Json(*option.Face) : Json()},
                         {"result", option.Result}});
    }
    Json document = {{"hex", home_star::Number(target.first, target.second)},
                     {"centre", {{"x", centre.x}, {"y", centre.y}}},
                     {"edge", EdgeSize.Read<int>(grid)},
                     {"face", face},
                     {"level", face ? FaceBand : DistanceTolerance},
                     {"candidates", index}};
    std::ofstream out(fs::path(folder) / "index.json", std::ios::binary | std::ios::trunc);
    out << document.dump();
}

}  // namespace hades::pilot::scan
