#include "outcomes.hpp"

#include "game_names.hpp"
#include "log.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <vector>

namespace hades::watcher::outcomes {

namespace {

using Clock = std::chrono::system_clock;
constexpr auto ScheduleWait = std::chrono::seconds(30);

const game::ClassName CommandManager{"Logic", "Logic", "LogicCommandManager"};
const game::MethodName ExecuteCommand{CommandManager, "ExecuteCommand", 2};
const game::FieldName ManagerStar{CommandManager, "m_solarSystem"};
const game::MethodName SendNotification{names::LogicSolarSystem, "SendSolarSystemNotification", 5};
const game::ClassName Notification{"Logic", "Logic", "LogicNotification"};
const game::ClassName NotificationType{Notification, "NotificationType"};
const game::MethodName GetCommandType{names::LogicCommand, "GetCommandType", 0};
const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};
const game::FieldName CommandError{names::LogicCommand, "ErrorTID"};
const game::ClassName DataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName DataTablesInstance{DataTables, "Instance"};
const game::MethodName GetLocString{DataTables, "GetLocString", {"System.String"}};

struct Pending {
    int type;
    std::string name;
    Clock::time_point at;
};
std::mutex lock;
std::vector<Pending> pending;

using ExecuteCode = bool (*)(game::Object *, game::Object *, int, const game::MethodInfo *);
ExecuteCode originalExecute;
using NotifyCode = void (*)(game::Object *, int64_t, int, game::String *, game::String *, int,
                            const game::MethodInfo *);
NotifyCode originalNotify;

int CommandType(game::Object *command) {
    return game::CallVirtual<int>(command, GetCommandType);
}

// The star and player the watcher is in, or nulls.
std::pair<game::Ref, game::Ref> Current() {
    game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
    if (!app) return {nullptr, nullptr};
    return {names::CurrentSolarSystem.Read<game::Object *>(app), names::LocalPlayer.Read<game::Object *>(app)};
}

// The game's own code calls these, on the thread running the client's update. Nothing thrown here may reach it.
bool ExecuteHook(game::Object *manager, game::Object *command, int subtick, const game::MethodInfo *method) {
    bool ran = originalExecute(manager, command, subtick, method);
    try {
        auto [system, player] = Current();
        if (!player || !command || CommandPlayer.Read<int64_t>(command) != names::PlayerId(player) ||
            ManagerStar.Read<game::Object *>(manager) != system) {
            return ran;
        }
        std::string name = Describe(command);
        int type = CommandType(command);
        {
            ::hades::game::LockGuard guard(lock);
            auto found =
                std::find_if(pending.begin(), pending.end(), [&](const Pending &entry) { return entry.type == type; });
            if (found != pending.end()) pending.erase(found);
        }
        std::string error = game::Text(CommandError.Read<game::String *>(command));
        log::Line(ran ? "the game ran " + name
                      : "PROBLEM: the game skipped " + name + " as invalid" +
                            (error.empty() ? "" : ": " + Text(error)));
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: could not follow a command the game ran: ") + error.what());
    }
    return ran;
}

void NotifyHook(game::Object *system, int64_t playerId, int type, game::String *param, game::String *param2,
                int earlier, const game::MethodInfo *method) {
    originalNotify(system, playerId, type, param, param2, earlier, method);
    try {
        auto [current, player] = Current();
        if (!player || playerId != names::PlayerId(player) || system != current) return;
        log::Line("game notice: " + game::EnumName(NotificationType, type));
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: could not read a game notice: ") + error.what());
    }
}

}  // namespace

void Install() {
    static std::once_flag once;
    std::call_once(once, [] {
        game::Hook(ExecuteCommand, ExecuteHook, originalExecute);
        game::Hook(SendNotification, NotifyHook, originalNotify);
    });
}

void Sent(game::Object *command) {
    Pending entry{CommandType(command), Describe(command), Clock::now()};
    ::hades::game::LockGuard guard(lock);
    pending.push_back(std::move(entry));
}

void Check() {
    std::vector<std::string> late;
    {
        ::hades::game::LockGuard guard(lock);
        auto now = Clock::now();
        for (const auto &entry : pending) {
            if (now - entry.at > ScheduleWait) late.push_back(entry.name);
        }
        std::erase_if(pending, [&](const Pending &entry) { return now - entry.at > ScheduleWait; });
    }
    for (const auto &name : late) {
        log::Line("PROBLEM: the server did not schedule " + name + " within " +
                  std::to_string(std::chrono::seconds(ScheduleWait).count()) + " s");
    }
}

void Reset() {
    ::hades::game::LockGuard guard(lock);
    pending.clear();
}

std::string Describe(game::Object *command) {
    std::string name = game::ShortClassOf(command);
    if (name.rfind("Logic", 0) == 0) name = name.substr(5);
    return name + " (type " + std::to_string(CommandType(command)) + ")";
}

std::string Text(const std::string &tid) {
    try {
        game::Object *tables = DataTablesInstance.Read<game::Object *>(nullptr);
        if (!tables) return tid;
        std::string text =
            game::Text(game::Call([&] { return GetLocString.As<game::String *>()[tables](game::NewString(tid)); }));
        return text.empty() || text == tid ? tid : text + " (" + tid + ")";
    } catch (const std::exception &) {
        return tid;
    }
}

}  // namespace hades::watcher::outcomes
