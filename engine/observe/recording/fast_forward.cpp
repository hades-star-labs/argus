#include "fast_forward.hpp"

#include "rebuild.hpp"

#include "game.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "gzip.hpp"
#include "home_view.hpp"
#include "log.hpp"
#include "service_state.hpp"

#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>

namespace hades::pilot::fast_forward {

namespace {

namespace fs = std::filesystem;
using game::Object;
using service::Json;

constexpr auto SampleEvery = std::chrono::minutes(5);

const game::MethodName FastForwardSystem{names::LogicSolarSystem, "FastForwardSystem", 1};
const game::MethodName ProcessDelayed{names::LogicSolarSystem, "ProcessDelayedAddedAndRemovedObjects", 0};
const game::MethodName IsInFastForward{names::LogicSolarSystem, "IsInFastForward", 0};
const game::FieldName SecondsIn{names::LogicSolarSystem, "m_secondsInFastForward"};
const game::FieldName SolarSystemId{names::LogicSolarSystem, "SolarSystemID"};
const game::FieldName OwnerPlayerId{names::LogicSolarSystem, "OwnerPlayerId"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};

struct Recording {
    game::Handle system;
    std::string folder;
    utc::Time saved, arrived, lastKept;
    int seconds = 0, steps = 0, visit = -1;
    std::vector<Json> states;
};

// The fast-forward under way on this thread, if it is being written down.
thread_local std::unique_ptr<Recording> recording;
// A rebuild's visits still to fast-forward, and the file written for each such visit.
thread_local std::optional<std::deque<OfflineVisit>> offline;
thread_local std::optional<std::map<int, std::string>> written;
// The live client's session folder and its local player, while the service is logged in.
std::mutex liveLock;
std::optional<std::string> liveFolder;
std::function<std::optional<int64_t>()> livePlayer;

using FastForwardCode = void (*)(Object *, int, const game::MethodInfo *);
using ProcessCode = void (*)(Object *, const game::MethodInfo *);
FastForwardCode originalFastForward;
ProcessCode originalProcess;

Json Sample(Object *system, utc::Time at) {
    return {{"at", utc::UnixMilliseconds(at)}, {"home", home_view::State(system, nullptr, 0)}};
}

std::string Save(const Recording &kept) {
    Object *system = kept.system.Get();
    int64_t star = SolarSystemId.Read<int64_t>(system);
    std::string path = (fs::path(kept.folder) / ("fastforward-" + std::to_string(star) + "-" +
                                                 std::to_string(utc::UnixSeconds(kept.arrived)) + ".json.gz"))
                           .string();
    Object *grid = HexGrid.Read<Object *>(system);
    Json sectors = Json::array();
    auto *list = GridSectors.Read<game::List<Object *> *>(grid);
    for (int i = 0; list && i < list->size; i++) {
        Object *sector = list->items->m_Items[i];
        if (!sector) continue;
        auto centre = game::Run<objects::Vector2>(GetCenterPosition, sector, grid);
        sectors.push_back(
            {{"q", SectorQ.Read<int>(sector)}, {"r", SectorR.Read<int>(sector)}, {"x", centre.x}, {"y", centre.y}});
    }
    Json document = {{"star", star},
                     {"saved", utc::UnixMilliseconds(kept.saved)},
                     {"arrived", utc::UnixMilliseconds(kept.arrived)},
                     {"seconds", kept.seconds},
                     {"steps", kept.steps},
                     {"sectors", sectors},
                     {"states", kept.states}};
    {
        std::ofstream file(path + ".partial", std::ios::binary | std::ios::trunc);
        file << gzip::Stored(document.dump());
        if (!file)
            throw fs::filesystem_error("could not write", fs::path(path + ".partial"),
                                       std::make_error_code(std::errc::io_error));
    }
    fs::rename(path + ".partial", path);
    return path;
}

void Begin(Object *system, int seconds) {
    recording.reset();
    std::string folder;
    utc::Time arrived;
    int visit = -1;
    if (offline) {
        if (seconds <= 0 || offline->empty()) return;
        OfflineVisit next = offline->front();
        offline->pop_front();
        folder = next.folder;
        arrived = next.arrived;
        visit = next.visit;
    } else {
        std::optional<std::string> live;
        std::function<std::optional<int64_t>()> player;
        {
            ::hades::game::LockGuard guard(liveLock);
            live = liveFolder;
            player = livePlayer;
        }
        std::optional<int64_t> id = live && seconds > 0 && player ? player() : std::nullopt;
        if (!id || OwnerPlayerId.Read<int64_t>(system) != *id) return;
        folder = *live;
        arrived = utc::Now();
    }
    auto made = std::make_unique<Recording>();
    made->system = game::Handle(system);
    made->folder = folder;
    made->arrived = arrived;
    made->seconds = seconds;
    made->saved = arrived - std::chrono::seconds(seconds);
    made->visit = visit;
    made->states.push_back(Sample(system, made->saved));
    made->lastKept = made->saved;
    recording = std::move(made);
}

void Step(Object *system) {
    if (!recording || recording->system.Get() != system || !game::Run<bool>(IsInFastForward, system)) return;
    recording->steps++;
    utc::Time at = recording->saved + std::chrono::seconds(SecondsIn.Read<int>(system));
    if (at - recording->lastKept >= SampleEvery && at < recording->arrived) {
        recording->states.push_back(Sample(system, at));
        recording->lastKept = at;
    }
}

void End(Object *system) {
    if (!recording || recording->system.Get() != system) return;
    std::unique_ptr<Recording> done = std::move(recording);
    done->states.push_back(Sample(system, done->arrived));
    try {
        std::string path = Save(*done);
        if (written) {
            (*written)[done->visit] = path;
        } else {
            // Math.Round, halves to even.
            log::Line("the " + std::to_string((int64_t)std::nearbyint(done->seconds / 60.0)) +
                      " minutes away, fast-forwarded in " + std::to_string(done->steps) + " steps, written to " +
                      fs::path(path).filename().string());
        }
    } catch (const fs::filesystem_error &error) {
        log::Line(std::string("LOCAL: the time away was not written: ") + error.what());
    }
}

// The game's own code calls these. A failure in Begin or Step stops that fast-forward's recording; one in End is
// logged. Nothing thrown here may reach the game.
void FastForwardHook(Object *system, int seconds, const game::MethodInfo *method) {
    try {
        Begin(system, seconds);
    } catch (const std::exception &error) {
        recording.reset();
        log::Line(std::string("LOCAL: the time away is not being written: ") + error.what());
    }
    originalFastForward(system, seconds, method);
    try {
        End(system);
    } catch (const std::exception &error) {
        recording.reset();
        log::Line(std::string("LOCAL: the time away was not written: ") + error.what());
    }
}

void ProcessHook(Object *system, const game::MethodInfo *method) {
    originalProcess(system, method);
    try {
        Step(system);
    } catch (const std::exception &error) {
        recording.reset();
        log::Line(std::string("LOCAL: the time away is not being written: ") + error.what());
    }
}

}  // namespace

void Install() {
    static std::once_flag once;
    std::call_once(once, [] {
        game::Hook(FastForwardSystem, FastForwardHook, originalFastForward);
        game::Hook(ProcessDelayed, ProcessHook, originalProcess);
    });
}

void ExpectLive(std::optional<std::string> sessionFolder, std::function<std::optional<int64_t>()> localPlayer) {
    ::hades::game::LockGuard guard(liveLock);
    liveFolder = std::move(sessionFolder);
    livePlayer = std::move(localPlayer);
}

void Offline(std::vector<OfflineVisit> visits) {
    Install();
    offline = std::deque<OfflineVisit>(visits.begin(), visits.end());
    written = std::map<int, std::string>{};
}

std::map<int, std::string> Written() {
    std::map<int, std::string> files = written.value_or(std::map<int, std::string>{});
    offline.reset();
    written.reset();
    return files;
}

std::vector<std::string> Write(const std::string &sessionFolder, int64_t starId, bool files) {
    static const game::ClassName SolarSystemData{"Logic", "Logic", "LogicMessageSolarSystemData"};
    static const game::FieldName FastForwardSeconds{SolarSystemData, "m_numSecondsToFastForward"};
    Install();
    auto [visits, localPlayer] = rebuild::ReadVisits(sessionFolder, starId);
    double start = rebuild::SessionStart(sessionFolder);
    std::vector<OfflineVisit> offline;
    for (size_t i = 0; i < visits.size(); i++) {
        if (FastForwardSeconds.Read<int>(visits[i].Snapshot) <= 0) continue;
        // As DateTime.AddSeconds counts them: the whole seconds, then the fraction's ticks, each cut toward zero.
        double seconds = start + visits[i].ArrivalSeconds, whole = std::trunc(seconds);
        utc::Ticks ticks((int64_t)whole * 10'000'000 + (int64_t)((seconds - whole) * 10'000'000));
        offline.push_back({sessionFolder, utc::Time{} + ticks, (int)i});
    }
    Offline(std::move(offline));
    std::vector<std::string> kept;
    try {
        std::vector<std::optional<bool>> matched = rebuild::Run(sessionFolder, starId, {}, files);
        for (const auto &[visit, file] : Written()) {
            if (visit < (int)matched.size() && matched[visit] != false) {
                kept.push_back(file);
            } else {
                std::filesystem::remove(file);
            }
        }
    } catch (...) {
        Written();
        throw;
    }
    return kept;
}

}  // namespace hades::pilot::fast_forward
