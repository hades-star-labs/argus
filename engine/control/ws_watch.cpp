#include "ws_watch.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "log.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "session.hpp"
#include "tap.hpp"

#include <filesystem>
#include <map>

namespace hades::pilot::ws_watch {

namespace {

namespace fs = std::filesystem;
using namespace program::parts;
using namespace std::chrono_literals;

const game::FieldName ApplicationModeManager{names::ClientApplication, "m_modeManager"};
const game::FieldName InTransition{names::ClientApplication, "m_inTransition"};
const game::ClassName ModeManager{"client_lib", "client_lib", "ModeManager"};
const game::MethodName VisitSystem{ModeManager, "visitSystem", 1};
const game::MethodName CancelTransition{ModeManager, "CancelTransition", 0};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};

constexpr Seconds VisitRetry = 2min;
constexpr Seconds VisitRetryAfterRefusal = 10min;
constexpr Seconds VisitTimeout = 1min;
constexpr Seconds StatusWait = 20s;
constexpr Seconds StatusAskEvery = 5min;
constexpr Seconds NoteEvery = 1min;

std::string UtcNow(const char *format) {
    std::time_t seconds = std::time(nullptr);
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    char text[32];
    std::strftime(text, sizeof text, format, &parts);
    return std::string(text);
}

// The star's ships, as counts by side: the account's, its corporation's other players' and the rest. No names.
std::string ShipCounts(game::Object *system, game::Object *player) {
    int64_t me = names::PlayerId(player);
    int mine = 0, others = 0;
    std::map<int64_t, int> byOwner;
    for (game::Object *ship : objects::SortedValues(SortedShips.Read<game::Object *>(system))) {
        int64_t owner = objects::Owner(ship);
        if (owner == me) {
            mine++;
        } else {
            others++;
            byOwner[owner]++;
        }
    }
    return std::to_string(mine + others) + " ships: " + std::to_string(mine) + " the account's, " +
           std::to_string(others) + " of " + std::to_string(byOwner.size()) + " other owners";
}

}  // namespace

qs_watch::Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until,
                      Callbacks &callbacks) {
    callbacks.Reset();
    game::Handle app(NewApp(state));
    game::Handle accounts(NewAccounts(state));
    CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!HasAccount(accounts.Get())) {
        log::Line(state + "/login.info holds no account the client can read");
        return {1, false, false, std::nullopt, std::nullopt};
    }
    std::string tables = KeepTables(state, outFolder);
    Session session(
        (fs::path(outFolder) / ("session-" + UtcNow("%Y%m%d-%H%M%S") + "-ws-" + std::to_string(number))).string());
    session.Note("watcher White Star watch until " + utc::Iso(until) + "; data tables in " + tables);
    // Watch only: no command to any star; the allow list is the service's watch list (WatchTypes).
    tap::SetHomeStarCommandTypes({});
    tap::Begin(&session, Password(accounts.Get()));
    home_live::Begin(app.Get(), outFolder, "White Star watch, " + fs::path(session.Folder()).filename().string(),
                     session.Folder());
    log::Line("connecting for the White Star; recording to " + session.Folder());
    ConnectAndLogIn(app.Get(), accounts.Get(), callbacks);

    Ticker ticker(app.Get());
    std::optional<Seconds> loggedInAt, lastVisit, lastAsk, lastNote;
    bool noneNoted = false, inStarNoted = false;
    while (!stopping && !callbacks.LostReason() && !callbacks.ReloadRequested() && utc::Now() < until) {
        ticker.Step();
        Seconds now = ticker.Elapsed();
        if (callbacks.LoggedIn() && !loggedInAt) loggedInAt = now;
        std::vector<int64_t> white = callbacks.WhiteStarIds();
        int64_t target = white.empty() ? 0 : white.front();
        game::Object *current = names::CurrentSolarSystem.Read<game::Object *>(app.Get());
        game::Object *player = names::LocalPlayer.Read<game::Object *>(app.Get());
        game::Object *modes = ApplicationModeManager.Read<game::Object *>(app.Get());
        bool inTransition = InTransition.Read<bool>(app.Get());
        bool settled = callbacks.StarsLoaded() > 0 && modes && !inTransition;
        int64_t currentId = current ? names::SolarSystemId.Read<int64_t>(current) : 0;
        Seconds retry = callbacks.VisitRefused() ? VisitRetryAfterRefusal : VisitRetry;
        if (settled && target != 0 && currentId != target && (!lastVisit || now - *lastVisit > retry)) {
            callbacks.SetVisitRefused(false);
            lastVisit = now;
            session.Note("opening star " + std::to_string(target));
            log::Line("opening the White Star " + std::to_string(target));
            game::Invoke([&] { VisitSystem.As<void>()[modes](target); });
        } else if (inTransition && lastVisit && now - *lastVisit > VisitTimeout) {
            game::Invoke([&] { CancelTransition.As<void>()[modes](); });
            callbacks.SetVisitRefused(true);
            log::Line("the White Star did not open within " + std::to_string((int)VisitTimeout.count()) + " s");
        }
        if (callbacks.VisitRefused() && lastVisit && now == *lastVisit) log::Line("the server refused the White Star");
        bool needStatus = !callbacks.StatusReceived() || target == 0;
        if (needStatus && loggedInAt && now - *loggedInAt > StatusWait &&
            (!lastAsk || now - *lastAsk > StatusAskEvery)) {
            if (lastAsk && callbacks.StatusReceived() && target == 0 && !noneNoted) {
                log::Line("the corporation's status names no White Star");
                noneNoted = true;
            }
            lastAsk = now;
            Send(app.Get(), NewMessage(messages::AskForWhiteStarStatus));
        }
        bool inStar = settled && current && player && target != 0 && currentId == target;
        if (inStar && (!lastNote || now - *lastNote >= NoteEvery)) {
            lastNote = now;
            if (!inStarNoted) {
                log::Line(std::string("in the White Star") +
                          (objects::IsWhiteStar(current) ? ""
                                                         : " (the game does "
                                                           "not call it one)") +
                          "; recording until " + utc::HourMinute(until) + "Z");
                inStarNoted = true;
            }
            try {
                log::Line("White Star: " + game::Call([&] { return ShipCounts(current, player); }));
            } catch (const std::exception &error) {
                log::Line(std::string("LOCAL: the White Star's ships were not counted: ") + error.what());
            }
        }
        ::hades::game::Sleep(5ms);
    }

    std::optional<int> reason = callbacks.LostReason();
    bool reload = !reason && callbacks.ReloadRequested();
    session.Note(stopping ? "watch stopped"
                 : reason ? "connection lost: " + program::Describe(reason)
                 : reload ? "client restarting for new data tables"
                          : "the watch's time is up");
    if (reason || reload) {
        ShutDown(app.Get());
    } else {
        Leave(app.Get());
    }
    home_live::End();
    tap::End();
    session.Close();
    qs_watch::Ended ended;
    ended.lost = reason;
    ended.reload = reload;
    return ended;
}

}  // namespace hades::pilot::ws_watch
