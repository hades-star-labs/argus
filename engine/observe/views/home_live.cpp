#include "home_live.hpp"

#include "fast_forward.hpp"
#include "game_names.hpp"
#include "home_view.hpp"
#include "log.hpp"
#include "qs_view.hpp"
#include "replay.hpp"
#include "utc.hpp"

#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <mutex>

namespace hades::pilot::home_live {

namespace {

namespace fs = std::filesystem;
using game::Object;

constexpr double KeptSeconds = 60;
constexpr size_t StatusLines = 12;
constexpr auto WriteEvery = std::chrono::seconds(1);

const game::MethodName Tick{names::LogicSolarSystem, "Tick", 0};
const game::FieldName SolarSystemId{names::LogicSolarSystem, "SolarSystemID"};
const game::MethodName CurrentSubtick{names::LogicSolarSystem, "get_CurrentSubtick", 0};
const game::FieldName PlayerName{names::LogicPlayer, "Name"};

std::mutex statusLock;
std::deque<std::string> status;
// The rest is used on the thread running the client's update and the pilot's loop.
std::recursive_mutex lock;
game::Handle app;
std::string file;
std::string source;
game::Handle system;
std::unique_ptr<replay::Recorder> recorder;
// The player as last written, so the document keeps the HUD after the connection ends.
game::Handle player;
utc::Time lastWrite{};
bool failed = false;
// The connection's session folder, for the document as the login ended; none for none.
std::optional<std::string> sessionFolder;
std::optional<std::string> planFolder;
bool speedingUp = false;
std::optional<scan_preview::Planned> plannedScan;

// The Quantum Star, while it is the client's current star: recorded as the home star is, and written to
// <out>/live/qs-view.json with the same replay, the pilot's status lines, and no home state.
struct Quantum {
    std::string file;
    game::Handle system;
    std::unique_ptr<replay::Recorder> recorder;
    utc::Time lastWrite{};
    bool failed = false;
} quantum;

using TickCode = void (*)(Object *);
TickCode originalTick;

// The live view must never stop the pilot: the first failure is logged and the view stops for this run. The home
// star's and the Quantum Star's views stop each on their own.
void Guarded(const std::function<void()> &action, bool &stopped = failed, const char *view = "home star") {
    if (stopped) return;
    try {
        action();
    } catch (const std::exception &error) {
        stopped = true;
        // The C# line printed the exception with Console.WriteLine, outside the log.
        std::string at = utc::Iso(utc::Now()).substr(0, 19);
        at[10] = ' ';
        std::printf("%sZ the %s view stopped: %s\n", at.c_str(), view, error.what());
        std::fflush(stdout);
    }
}

void GuardedQuantum(const std::function<void()> &action) { Guarded(action, quantum.failed, "Quantum Star"); }

// Writes `data` to path.partial and renames it over path, so a reader never sees half a file; says why when it
// cannot (the system's reason and how far it got), and goes on through a write a signal interrupted.
void WriteWhole(const std::string &path, const std::string &data) {
    std::string partial = path + ".partial";
    int fd = ::open(partial.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) throw std::runtime_error("could not open " + partial + ": " + std::strerror(errno));
    size_t done = 0;
    while (done < data.size()) {
        ssize_t written = ::write(fd, data.data() + done, data.size() - done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            int error = written < 0 ? errno : EIO;
            ::close(fd);
            throw std::runtime_error("could not write " + partial + ": " + std::strerror(error) + " after " +
                                     std::to_string(done) + " of " + std::to_string(data.size()) + " bytes");
        }
        done += (size_t)written;
    }
    if (::close(fd) != 0) throw std::runtime_error("could not close " + partial + ": " + std::strerror(errno));
    fs::rename(partial, path);
}

ControlsSource &Source() {
    static ControlsSource source;
    return source;
}

service::Json Controls(Object *system, Object *player) { return Source() ? Source()(system, player) : service::Json(); }

std::string Write(bool live) {
    lastWrite = utc::Now();
    recorder->KeepFramesFrom(recorder->Now() - KeptSeconds);
    std::vector<std::string> lines;
    {
        ::hades::game::LockGuard guard(statusLock);
        lines.assign(status.begin(), status.end());
    }
    Object *appNow = app.Get();
    Object *localPlayer = appNow ? names::LocalPlayer.Read<Object *>(appNow) : nullptr;
    if (localPlayer) player = game::Handle(localPlayer);
    Object *star = system.Get();
    std::string json = home_view::Document(
        live, utc::UnixMilliseconds(utc::Now()), source, lines, star, player.Get(), *recorder,
        SolarSystemId.Read<int64_t>(star), scan_preview::Next(star, player.Get(), planFolder, plannedScan),
        {{"speedUp", speedingUp}}, live && player.Get() ? Controls(star, player.Get()) : service::Json());
    fs::create_directories(fs::path(file).parent_path());
    WriteWhole(file, json);
    return json;
}

std::vector<std::string> StatusLinesNow() {
    ::hades::game::LockGuard guard(statusLock);
    return {status.begin(), status.end()};
}

void WriteQuantum(bool live) {
    quantum.lastWrite = utc::Now();
    quantum.recorder->KeepFramesFrom(quantum.recorder->Now() - KeptSeconds);
    service::Json document = {{"live", live},
                              {"updated", utc::UnixMilliseconds(utc::Now())},
                              {"source", source},
                              {"status", StatusLinesNow()},
                              {"replay", quantum.recorder->ToJson(SolarSystemId.Read<int64_t>(quantum.system.Get()))}};
    Object *appNow = app.Get();
    Object *localPlayer = appNow ? names::LocalPlayer.Read<Object *>(appNow) : nullptr;
    if (live && localPlayer) {
        service::Json controls = Controls(quantum.system.Get(), localPlayer);
        if (!controls.is_null()) document["controls"] = controls;
    }
    fs::create_directories(fs::path(quantum.file).parent_path());
    WriteWhole(quantum.file, document.dump());
}

void SampleQuantum(Object *ticked, Object *localPlayer) {
    if (quantum.file.empty()) return;
    GuardedQuantum([&] {
        if (!qs_view::IsQuantumStar(ticked)) return;
        if (ticked != quantum.system.Get()) {
            quantum.system = game::Handle(ticked);
            auto *name = PlayerName.Read<game::String *>(localPlayer);
            quantum.recorder = std::make_unique<replay::Recorder>(
                ticked, game::Run<int>(CurrentSubtick, ticked), names::PlayerId(localPlayer),
                name ? std::optional(game::Text(name)) : std::nullopt);
        }
        quantum.recorder->Sample();
    });
}

void TickHook(Object *ticked) {
    originalTick(ticked);
    try {
        ::hades::game::LockGuard guard(lock);
        Object *appNow = app.Get();
        if (!appNow || ticked != names::CurrentSolarSystem.Read<Object *>(appNow)) return;
        Object *localPlayer = names::LocalPlayer.Read<Object *>(appNow);
        if (!localPlayer) return;
        if (SolarSystemId.Read<int64_t>(ticked) != names::HomeSolarSystemId(localPlayer)) {
            SampleQuantum(ticked, localPlayer);
            return;
        }
        Guarded([&] {
            if (ticked != system.Get()) {
                system = game::Handle(ticked);
                auto *name = PlayerName.Read<game::String *>(localPlayer);
                recorder = std::make_unique<replay::Recorder>(ticked, game::Run<int>(CurrentSubtick, ticked),
                                                              names::PlayerId(localPlayer),
                                                              name ? std::optional(game::Text(name)) : std::nullopt);
            }
            recorder->Sample();
        });
    } catch (const std::exception &) {
        // Reading the client's current star failed before the guard; the view goes on at the next tick.
    }
}

}  // namespace

void Install() {
    static std::once_flag once;
    std::call_once(once, [] { game::Hook(Tick, TickHook, originalTick); });
}

void Begin(Object *newApp, const std::string &outFolder, const std::string &newSource,
           std::optional<std::string> folder) {
    ::hades::game::LockGuard guard(lock);
    app = game::Handle(newApp);
    file = (fs::path(outFolder) / "live" / "home.json").string();
    quantum.file = (fs::path(outFolder) / "live" / "qs-view.json").string();
    quantum.system = game::Handle();
    quantum.recorder.reset();
    quantum.failed = false;
    source = newSource;
    sessionFolder = folder;
    // The time away the client fast-forwards as it arrives, written down beside the session (fast_forward.cpp).
    auto watched = std::make_shared<game::Handle>(newApp);
    fast_forward::ExpectLive(folder, [watched]() -> std::optional<int64_t> {
        Object *local = watched->Get() ? names::LocalPlayer.Read<Object *>(watched->Get()) : nullptr;
        return local ? std::optional(names::PlayerId(local)) : std::nullopt;
    });
    system = game::Handle();
    recorder.reset();
    player = game::Handle();
    failed = false;  // a view that stopped in an earlier visit starts again with this one
}

void Note(const std::string &line) {
    ::hades::game::LockGuard guard(statusLock);
    status.push_back(line);
    while (status.size() > StatusLines) status.pop_front();
}

namespace {
// The pilot's own log lines go to the status panel from the start of the process.
[[maybe_unused]] const bool listening = (log::AddListener(Note), true);
}  // namespace

void Flush() {
    ::hades::game::LockGuard guard(lock);
    if (quantum.recorder && utc::Now() - quantum.lastWrite >= WriteEvery) {
        GuardedQuantum([] {
            Object *appNow = app.Get();
            WriteQuantum(appNow && names::CurrentSolarSystem.Read<Object *>(appNow) == quantum.system.Get());
        });
    }
    if (!recorder || utc::Now() - lastWrite < WriteEvery) return;
    Guarded([] {
        Object *appNow = app.Get();
        Write(appNow && names::CurrentSolarSystem.Read<Object *>(appNow) == system.Get());
    });
}

void End() {
    ::hades::game::LockGuard guard(lock);
    if (quantum.recorder) GuardedQuantum([] { WriteQuantum(false); });
    quantum.recorder.reset();
    quantum.system = game::Handle();
    if (recorder) {
        Guarded([] {
            std::string json = Write(false);
            if (sessionFolder && fs::is_directory(*sessionFolder)) {
                std::string path = (fs::path(*sessionFolder) /
                                    ("home-" + std::to_string(SolarSystemId.Read<int64_t>(system.Get())) + ".json"))
                                       .string();
                WriteWhole(path, json);
            }
        });
    }
    app = game::Handle();
    sessionFolder.reset();
    fast_forward::ExpectLive(std::nullopt, nullptr);
}

void Rewrite() {
    ::hades::game::LockGuard guard(lock);
    if (!app.Get() && recorder) Guarded([] { Write(false); });
}

void SetPlanFolder(std::optional<std::string> folder) {
    ::hades::game::LockGuard guard(lock);
    planFolder = std::move(folder);
}
std::optional<std::string> PlanFolder() {
    ::hades::game::LockGuard guard(lock);
    return planFolder;
}
void SetSpeedingUp(bool value) {
    ::hades::game::LockGuard guard(lock);
    speedingUp = value;
}
bool SpeedingUp() {
    ::hades::game::LockGuard guard(lock);
    return speedingUp;
}
// Set once, as the program starts and before the runtime does, so with no lock (LockGuard needs the runtime).
void SetControlsSource(ControlsSource source) { Source() = std::move(source); }

void SetPlannedScan(std::optional<scan_preview::Planned> planned) {
    ::hades::game::LockGuard guard(lock);
    plannedScan = planned;
}
std::optional<scan_preview::Planned> PlannedScan() {
    ::hades::game::LockGuard guard(lock);
    return plannedScan;
}

}  // namespace hades::pilot::home_live
