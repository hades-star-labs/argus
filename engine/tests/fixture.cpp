#include "fixture.hpp"

#include "home_star.hpp"
#include "log.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>

namespace hades::test {

const game::ClassName ClientApplication{"client_lib", "client_lib", "ClientApplication"};
const game::ClassName LogicSolarSystem{"Logic", "Logic", "LogicSolarSystem"};
const game::MethodName ApplicationUpdate{ClientApplication, "Update", 1};
const game::MethodName SystemTick{LogicSolarSystem, "Tick", 0};
const game::FieldName AcknowledgedCheckpoint{ClientApplication, "m_acknowledgedCheckpointSubtick"};

namespace {

const game::ClassName Callbacks_{"Logic", "Logic", "LogicCallbacks"};
const game::FieldName CallbacksInstance{Callbacks_, "Instance"};
const game::MethodName ApplicationConstructor{ClientApplication, ".ctor", 2};
const game::MethodName ApplicationReceive{ClientApplication, "ReceiveMessage", 1};
const game::FieldName ApplicationInstance{ClientApplication, "Instance"};
const game::FieldName CurrentSolarSystem{ClientApplication, "CurrentSolarSystem"};
const game::FieldName LocalPlayer{ClientApplication, "m_localPlayer"};
const game::ClassName MemoryStream{"mscorlib", "System.IO", "MemoryStream"};
const game::MethodName MemoryStreamOverBytes{MemoryStream, ".ctor", {"System.Byte[]"}};
const game::ClassName BinaryReader{"mscorlib", "System.IO", "BinaryReader"};
const game::MethodName BinaryReaderOverStream{BinaryReader, ".ctor", {"System.IO.Stream"}};
const game::MethodName ReadUInt16{BinaryReader, "ReadUInt16", 0};
const game::ClassName MessageGenerator{"Logic", "Logic", "LogicMessageGenerator"};
const game::MethodName CreateMessage{MessageGenerator, "createMessageFromType", 1};
const game::FieldName Counter{LogicSolarSystem, "m_planetGenerationSeed"};
const game::FieldName Subtick{LogicSolarSystem, "m_currentSubtick"};
const game::MethodName CalculateChecksum{LogicSolarSystem, "CalculateChecksum", 0};

std::string Environment(const char *name, const char *otherwise) {
    const char *value = std::getenv(name);
    return value && *value ? value : otherwise;
}

// The game calls LogicCallbacks.Instance's OnStartup at the end of ClientApplication's constructor and its
// OnSolarSystemDataReceived when the client has taken a star's data (LogicMessageSolarSystemData, handled within
// ReceiveMessage), but the compiler inlined those calls into the game's code (callbacks_aot.cpp), so nothing can
// override them. These hooks count them instead, when the tests make the call and LogicCallbacks.Instance is set; a
// call from the game's own code goes straight on (a frame of this program's own between the game's frames would stop
// the collector walking the stack).
bool FromGame(void *returnAddress) {
    Dl_info info;
    return dladdr(returnAddress, &info) && reinterpret_cast<uintptr_t>(info.dli_fbase) == game::Base();
}

using Constructor = void (*)(game::Object *, bool, game::String *, const game::MethodInfo *);
using Receive = void (*)(game::Object *, game::Object *, const game::MethodInfo *);
void *originalConstructor = nullptr, *originalReceive = nullptr;

void ConstructorHook(game::Object *app, bool flag, game::String *tables, const game::MethodInfo *method) {
    if (FromGame(__builtin_return_address(0))) {
        [[clang::musttail]] return reinterpret_cast<Constructor>(originalConstructor)(app, flag, tables, method);
    }
    reinterpret_cast<Constructor>(originalConstructor)(app, flag, tables, method);
    if (CallbacksInstance.Read<game::Object *>(nullptr)) Callbacks().startups++;
}

void ReceiveHook(game::Object *app, game::Object *message, const game::MethodInfo *method) {
    if (FromGame(__builtin_return_address(0))) {
        [[clang::musttail]] return reinterpret_cast<Receive>(originalReceive)(app, message, method);
    }
    reinterpret_cast<Receive>(originalReceive)(app, message, method);
    if (message && game::ShortClassOf(message) == "LogicMessageSolarSystemData" &&
        CallbacksInstance.Read<game::Object *>(nullptr)) {
        Callbacks().lastSystem = CurrentSolarSystem.Read<game::Object *>(app);
        Callbacks().systems++;
    }
}

// One client for the tables in use, made as the pilot makes it, with a LogicCallbacks of the tests' own.
game::Handle application;
game::Handle callbacks;

game::Object *App() {
    if (auto app = application.Get()) {
        ApplicationInstance.Write(nullptr, app);
        return app;
    }
    callbacks = game::Handle(Callbacks_.Get().CreateNewObjectParameters());
    CallbacksInstance.Write(nullptr, callbacks.Get());
    auto app = ClientApplication.Get().CreateNewInstance();
    game::Invoke([&] { ApplicationConstructor.As<void>()[app](false, game::NewString(Tables())); });
    application = game::Handle(app);
    return app;
}

}  // namespace

void InstallCallbackHooks() {
    game::HookAddress(ApplicationConstructor, reinterpret_cast<void *>(&ConstructorHook), &originalConstructor);
    game::HookAddress(ApplicationReceive, reinterpret_cast<void *>(&ReceiveHook), &originalReceive);
}

std::string Watcher() { return Environment("HADES_WATCHER", "/w"); }
std::string Tables() { return Environment("HADES_TABLES", "/game/tables"); }

bool Available(const std::string &session) {
    return std::filesystem::exists(std::filesystem::path(Watcher()) / session / "index.tsv");
}

CallbackCounts &Callbacks() {
    static CallbackCounts counts;
    return counts;
}

std::vector<uint8_t> Read(const std::string &folder, int type, size_t index) {
    std::vector<std::filesystem::path> matches;
    std::string suffix = "-server-" + std::to_string(type) + ".bin";
    for (const auto &entry : std::filesystem::directory_iterator(folder)) {
        std::string name = entry.path().filename().string();
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            matches.push_back(entry.path());
        }
    }
    if (matches.size() <= index) {
        throw std::runtime_error("no message " + std::to_string(type) + " number " + std::to_string(index) + " in " +
                                 folder);
    }
    std::sort(matches.begin(), matches.end());
    std::ifstream file(matches[index], std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

game::Object *Unpack(const std::vector<uint8_t> &plain) {
    return game::Call([&] {
        auto stream = MemoryStream.Get().CreateNewInstance();
        MemoryStreamOverBytes.As<void>()[stream](game::NewBytes(plain));
        auto reader = BinaryReader.Get().CreateNewInstance();
        BinaryReaderOverStream.As<void>()[reader](stream);
        uint16_t type = ReadUInt16.As<uint16_t>()[reader]();
        auto message = CreateMessage.As<game::Object *>()((int)type);
        if (!message) throw std::runtime_error("the game has no message type " + std::to_string(type));
        // Unpackage is virtual: the message's own class decides which body runs.
        game::Class(message).GetMethod("Unpackage", 1).cast<void>()[message](reader);
        return message;
    });
}

Login Load(const std::string &session) {
    std::string folder = Watcher() + "/" + session;
    game::Object *app = App();
    // ReceiveMessage hands a message to the client's handler for its class, as the C# tests do through the
    // handlers' table.
    for (int type : {20008, 20003}) {
        game::Object *message = Unpack(Read(folder, type));
        game::Call([&] { ApplicationReceive.As<void>()[app](message); });
    }
    return {app, CurrentSolarSystem.Read<game::Object *>(app), LocalPlayer.Read<game::Object *>(app)};
}

void Deliver(const Login &login, const std::string &session, int type, size_t index) {
    game::Object *message = Unpack(Read(Watcher() + "/" + session, type, index));
    game::Call([&] { ApplicationReceive.As<void>()[login.app](message); });
}

Login LoadStar(const std::string &session, size_t star) {
    Login login = Load(session);
    if (star == 0) return login;
    game::Object *message = Unpack(Read(Watcher() + "/" + session, 20003, star));
    game::Call([&] { ApplicationReceive.As<void>()[login.app](message); });
    return {login.app, CurrentSolarSystem.Read<game::Object *>(login.app), LocalPlayer.Read<game::Object *>(login.app)};
}

StarState State(game::Object *system) {
    return {Counter.Read<int>(system), Subtick.Read<int>(system),
            game::Call([&] { return CalculateChecksum.As<int>()[system](); })};
}

void Tick(game::Object *system, long ticks) {
    auto tick = SystemTick.As<void>();
    tick[system];
    game::Invoke([&] {
        for (long number = 0; number < ticks; number++) tick();
    });
}

std::function<bool(game::Object *command)> Sender(game::Object *system, game::Object *player,
                                                  std::vector<game::Handle> *sent) {
    auto send = hades::pilot::home_star::CopySender(system, player);
    return [send, sent](game::Object *command) {
        if (!send(command)) return false;
        if (sent) sent->emplace_back(command);
        return true;
    };
}

double Play(game::Object *system, double limitSeconds, const std::function<void(double seconds)> &step,
            const std::function<bool()> &done) {
    for (long tick = 1; tick <= (long)(limitSeconds * TicksPerSecond); tick++) {
        game::Run<void>(SystemTick, system);
        double now = tick / (double)TicksPerSecond;
        step(now);
        if (done()) return now;
    }
    return limitSeconds;
}

namespace {

std::mutex capturedLock;
std::string captured;

void Capture(const char *line, bool) {
    std::lock_guard guard(capturedLock);
    captured += line;
    captured += '\n';
}

}  // namespace

CapturedLog::CapturedLog() {
    {
        std::lock_guard guard(capturedLock);
        captured.clear();
    }
    hades::pilot::log::SetSink(Capture);
}

CapturedLog::~CapturedLog() { hades::pilot::log::SetSink(nullptr); }

std::string CapturedLog::Text() const {
    std::lock_guard guard(capturedLock);
    return captured;
}

std::vector<std::string> CapturedLog::Lines() const {
    std::vector<std::string> lines;
    std::istringstream text(Text());
    for (std::string line; std::getline(text, line);) lines.push_back(line);
    return lines;
}

}  // namespace hades::test
