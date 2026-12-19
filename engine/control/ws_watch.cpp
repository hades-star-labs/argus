#include "ws_watch.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "log.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "rebuild.hpp"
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

std::string SideOf(game::Object *system, int64_t owner, std::optional<int64_t> ours) {
    if (owner == 0) return "Cerberus";
    std::optional<int64_t> alliance = objects::AllianceOf(system, owner);
    if (!alliance || !ours) return "unknown";
    return *alliance != 0 && *alliance == *ours ? "ours" : "theirs";
}

}  // namespace

struct LossWatch::Seen {
    std::string ship, side;
    std::optional<std::string> hitBy;
    rebuild::LastSeen state;
};

std::vector<Loss> LossWatch::Look(game::Object *system, std::optional<int64_t> ourAlliance) {
    static const game::FieldName LastDamager{objects::LogicCapitalShip, "LastDamagerPlayerId"};
    std::map<int, std::shared_ptr<Seen>> now;
    for (game::Object *ship : objects::SortedValues(SortedShips.Read<game::Object *>(system))) {
        auto seen = std::make_shared<Seen>();
        seen->ship = rebuild::Label(ship);
        seen->side = SideOf(system, objects::Owner(ship), ourAlliance);
        int64_t hitter = LastDamager.Read<int64_t>(ship);
        if (hitter != 0) seen->hitBy = SideOf(system, hitter, ourAlliance);
        seen->state = rebuild::See(ship);
        now[objects::ObjectId(ship)] = seen;
    }
    std::vector<Loss> losses;
    for (const auto &[id, seen] : alive_) {
        if (now.count(id)) continue;
        Loss loss{seen->ship, seen->side, rebuild::HowLost(seen->state), seen->hitBy};
        tally_[loss.Side][loss.How]++;
        losses.push_back(loss);
    }
    alive_ = std::move(now);
    return losses;
}

std::string LossWatch::Tally() const {
    if (tally_.empty()) return "no ships lost";
    std::string text;
    for (const auto &[side, kinds] : tally_) {
        text += (text.empty() ? "" : "; ") + side + ":";
        bool first = true;
        for (const auto &[how, count] : kinds) {
            text += (first ? " " : ", ") + std::to_string(count) + " " + how;
            first = false;
        }
    }
    return text;
}

std::map<std::string, int> LossWatch::Present() const {
    std::map<std::string, int> sides;
    for (const auto &[id, seen] : alive_) sides[seen->side]++;
    return sides;
}

namespace {

std::string Clock(double seconds) {
    int whole = (int)seconds;
    char text[16];
    std::snprintf(text, sizeof text, "%d:%02d:%02d", whole / 3600, whole / 60 % 60, whole % 60);
    return text;
}

std::string Sides(const std::map<std::string, int> &sides) {
    std::string text;
    for (const auto &[side, count] : sides) text += (text.empty() ? "" : ", ") + side + " " + std::to_string(count);
    return text;
}

}  // namespace

bool LookAhead(const std::string &sessionFolder, int64_t starId, double minutes, std::ostream &out) {
    std::optional<int64_t> ours = rebuild::OurAlliance(sessionFolder);
    if (!ours) out << "the recording keeps no corporation for the account: every side is unknown" << std::endl;
    LossWatch watch;
    std::optional<double> start, aheadFrom;
    int nextCount = 0;
    std::optional<std::map<std::string, int>> shown;
    std::map<std::string, std::map<std::string, int>> aheadTally;
    auto look = [&](game::Object *system, double seconds, bool isAhead) {
        if (!start) start = seconds;
        for (const Loss &loss : watch.Look(system, ours)) {
            out << (isAhead ? "ahead    " : "recorded ") << Clock(seconds - *start) << "  " << Describe(loss) << "\n";
            if (isAhead) aheadTally[loss.Side][loss.How]++;
        }
        if (isAhead) {
            if (!aheadFrom) aheadFrom = seconds;
            if (seconds - *aheadFrom >= nextCount * 600.0) {
                nextCount++;
                if (!shown || *shown != watch.Present()) {
                    shown = watch.Present();
                    out << "ahead    " << Clock(seconds - *start) << "  in the star: " << Sides(*shown) << "\n";
                }
            }
        }
    };
    std::vector<std::optional<bool>> matched = rebuild::Run(
        sessionFolder, starId, [&](game::Object *system, size_t, double seconds) { look(system, seconds, false); },
        false, {minutes * 60, [&](game::Object *system, size_t, double seconds) { look(system, seconds, true); }});
    out << "in the star at the end: " << Sides(watch.Present()) << "\n";
    out << "lost in all: " << watch.Tally() << "\n";
    std::string aheadText;
    for (const auto &[side, kinds] : aheadTally) {
        aheadText += (aheadText.empty() ? "" : "; ") + side + ":";
        bool first = true;
        for (const auto &[how, count] : kinds) {
            aheadText += (first ? " " : ", ") + std::to_string(count) + " " + how;
            first = false;
        }
    }
    out << "lost ahead: " << (aheadText.empty() ? "none" : aheadText) << std::endl;
    return !matched.empty() && matched.back() == true;
}

std::string Describe(const Loss &loss) {
    std::string how = loss.How == "jumped" ? "jumped out" : loss.How;
    return loss.Side + " lost " + loss.Ship + " (" + how + ")" + (loss.HitBy ? ", last hit by " + *loss.HitBy : "");
}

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
    LossWatch losses;
    int lastSubtick = -1;
    std::optional<int64_t> ourAlliance;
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
        // Each tick of the White Star, the ships gone since the last one.
        if (inStar && names::CurrentSubtick(current) != lastSubtick) {
            lastSubtick = names::CurrentSubtick(current);
            try {
                game::Call([&] {
                    static const game::FieldName PlayerAllianceId{names::LogicHumanPlayer, "AllianceId"};
                    if (!ourAlliance) {
                        int64_t id = PlayerAllianceId.Read<int64_t>(player);
                        if (id != 0) ourAlliance = id;
                    }
                    for (const Loss &loss : losses.Look(current, ourAlliance)) {
                        log::Line("White Star: " + Describe(loss));
                        session.Note("loss: " + Describe(loss));
                    }
                    return 0;
                });
            } catch (const std::exception &error) {
                log::Line(std::string("LOCAL: the White Star's losses were not followed: ") + error.what());
            }
        }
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
                log::Line("White Star: " + game::Call([&] { return ShipCounts(current, player); }) + "; " +
                          losses.Tally());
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
