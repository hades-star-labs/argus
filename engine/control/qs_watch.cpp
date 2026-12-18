#include "qs_watch.hpp"

#include "game_names.hpp"
#include "home_live.hpp"
#include "log.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "qs_view.hpp"
#include "session.hpp"
#include "tap.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

namespace hades::pilot::qs_watch {

namespace {

namespace fs = std::filesystem;
using namespace program::parts;
using namespace std::chrono_literals;
using service::Json;

const game::FieldName ApplicationModeManager{names::ClientApplication, "m_modeManager"};
const game::FieldName InTransition{names::ClientApplication, "m_inTransition"};
const game::ClassName ModeManager{"client_lib", "client_lib", "ModeManager"};
const game::MethodName VisitSystem{ModeManager, "visitSystem", 1};
const game::MethodName CancelTransition{ModeManager, "CancelTransition", 0};
const game::FieldName AskAllianceId{messages::AskForAllianceInfo.Class(), "AllianceId"};

constexpr Seconds VisitRetry = 2min;
constexpr Seconds VisitRetryAfterRefusal = 10min;
constexpr Seconds VisitTimeout = 1min;
constexpr Seconds StatusWait = 20s;
constexpr Seconds StatusAskEvery = 15min;
constexpr Seconds WriteEvery = 1min;
constexpr Seconds TrackEvery = 250ms;
constexpr int TicksPerSecond = 20;

// Written beside and moved over, so a reader never sees half a file.
void WriteJson(const fs::path &path, const Json &json) {
    fs::create_directories(path.parent_path());
    fs::path partial = path.string() + ".partial";
    {
        std::ofstream file(partial, std::ios::trunc);
        file << json.dump();
        if (!file) throw std::runtime_error("could not write " + partial.string());
    }
    fs::rename(partial, path);
}

Json ReadJson(const fs::path &path) {
    std::ifstream file(path);
    if (!file) return nullptr;
    std::stringstream text;
    text << file.rdbuf();
    try {
        return Json::parse(text.str());
    } catch (const nlohmann::json::exception &) {
        return nullptr;
    }
}

int64_t PlayerIdOf(const Json &player) { return player.is_object() ? player.at("id").get<int64_t>() : 0; }

// What an entry tells, its time aside.
auto Identity(const Json &entry) {
    return std::make_tuple(entry.at("type").get<std::string>(), PlayerIdOf(entry.at("player")),
                           PlayerIdOf(entry.at("player2")), entry.at("object").get<int>(), entry.at("data").get<int>());
}

// Writes the document and adds the log, and the kills and losses seen since the last write, to the flare-up's
// running copy; true while a flare-up is under way. Kills seen between flare-ups are dropped.
bool Record(game::Object *system, const std::string &outFolder, const std::string &sessionFolder, Json &kills,
            Ended &ended) {
    Json state = qs_view::State(system);
    ended.timers = std::pair(state.at("timers").at("ticksToReveal").get<int>(),
                             state.at("timers").at("ticksToConceal").get<int>());
    ended.timersAt = utc::Now();
    utc::Time now = utc::Now();
    std::optional<std::string> flare = FlareKey(state, now);
    WriteJson(fs::path(outFolder) / "live" / "qs.json", {{"updated", utc::UnixMilliseconds(now)},
                                                         {"session", fs::path(sessionFolder).filename().string()},
                                                         {"flare", flare ? Json(*flare) : Json()},
                                                         {"state", state}});
    // Every player seen, kept for good: older recordings name players without ids or Red Star levels.
    fs::path registerPath = fs::path(outFolder) / "qs" / "players.json";
    Json players = MergePlayers(ReadJson(registerPath), state.at("players"), utc::UnixSeconds(now));
    if (players != ReadJson(registerPath)) WriteJson(registerPath, players);
    // Damage dealt and taken since the last write.
    Json damage = qs_view::TakeDamage();
    if (!flare) {
        kills = Json::array();
        return false;
    }
    fs::path kept = fs::path(outFolder) / "qs" / ("flare-" + *flare + ".json");
    Json before = ReadJson(kept);
    bool had = before.is_object();
    Json entries = MergeLog(had ? before.at("log") : Json::array(), state.at("log"));
    Json events = had && before.contains("events") ? before.at("events") : Json::array();
    for (const Json &kill : kills) events.push_back(kill);
    kills = Json::array();
    // Per player id, added to what the flare-up's file holds: the hit points and the hydrogen.
    Json totals = had && before.contains("damage") ? before.at("damage") : Json::object();
    for (const auto &[player, tally] : damage.items()) {
        Json &total = totals[player];
        for (const auto &[key, value] : tally.items()) {
            total[key] = (total.contains(key) ? total.at(key).get<int64_t>() : 0) + value.get<int64_t>();
        }
    }
    // The flare-up's end as the timer gives it, when this watch first saw it, its log, the kills, losses, jumps and
    // refreshes seen, the damage per player, and the last document.
    WriteJson(kept,
              {{"flare", *flare},
               {"updated", utc::UnixMilliseconds(now)},
               {"end", utc::UnixSeconds(now) + state.at("timers").at("ticksToConceal").get<int>() / TicksPerSecond},
               {"first", had ? before.at("first") : Json(utc::UnixSeconds(now))},
               {"log", entries},
               {"events", events},
               {"damage", totals},
               {"last", state}});
    return true;
}

}  // namespace

Json MergePlayers(const Json &kept, const Json &players, int64_t now) {
    Json merged = kept.is_object() ? kept : Json::object();
    for (const Json &player : players) {
        if (!player.is_object() || !player.contains("id")) continue;
        Json &entry = merged[std::to_string(player.at("id").get<int64_t>())];
        std::string name = player.value("name", "");
        if (!entry.contains("firstSeen")) entry["firstSeen"] = now;
        entry["lastSeen"] = now;
        entry["name"] = name;
        Json &names = entry["names"];
        if (!names.is_array()) names = Json::array();
        if (std::find(names.begin(), names.end(), Json(name)) == names.end()) names.push_back(name);
        int level = player.value("rsLevel", 0);
        if (level > 0) {
            if (entry.value("rsLevel", 0) != level) entry["rsLevelSince"] = now;
            entry["rsLevel"] = level;
            entry["rsLevelAt"] = now;
        }
    }
    return merged;
}

Json MergeLog(const Json &kept, const Json &log) {
    Json merged = kept.is_array() ? kept : Json::array();
    // Each kind of entry in time order, kept and read alike, paired in order while a second or less apart: a read
    // taken after a reload has its entries a second later together.
    using Key = decltype(Identity(Json()));
    std::map<Key, std::vector<size_t>> keptOf, readOf;
    for (size_t i = 0; i < merged.size(); i++) keptOf[Identity(merged[i])].push_back(i);
    for (size_t i = 0; i < log.size(); i++) readOf[Identity(log[i])].push_back(i);
    auto time = [](const Json &entry) { return entry.at("time").get<int>(); };
    std::vector<bool> paired(log.size(), false);
    for (auto &[key, reads] : readOf) {
        std::vector<size_t> &olds = keptOf[key];
        auto byTime = [&](const Json &list) {
            return [&](size_t a, size_t b) { return time(list[a]) < time(list[b]); };
        };
        std::stable_sort(olds.begin(), olds.end(), byTime(merged));
        std::stable_sort(reads.begin(), reads.end(), byTime(log));
        for (size_t o = 0, r = 0; o < olds.size() && r < reads.size();) {
            int apart = time(log[reads[r]]) - time(merged[olds[o]]);
            if (std::abs(apart) <= 1) {
                merged[olds[o]]["time"] = time(log[reads[r]]);
                paired[reads[r]] = true;
                o++, r++;
            } else if (apart > 0) {
                o++;
            } else {
                r++;
            }
        }
    }
    for (size_t i = 0; i < log.size(); i++) {
        if (!paired[i]) merged.push_back(log[i]);
    }
    return merged;
}

std::optional<std::string> FlareKey(const Json &document, utc::Time now) {
    if (!document.is_object()) return std::nullopt;
    int ticks = document.at("timers").at("ticksToConceal").get<int>();
    if (ticks <= 0) return std::nullopt;
    // The hour nearest the end: reads a minute apart agree, as the end stays put while the timer counts down, unless
    // it falls within seconds of a half hour.
    utc::Time end = now + utc::Seconds((double)ticks / TicksPerSecond);
    std::time_t seconds = utc::UnixSeconds(end) + 1800;
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H", &parts);
    return std::string(text);
}

Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until, Callbacks &callbacks,
            bool peek) {
    callbacks.Reset();
    game::Handle app(NewApp(state));
    game::Handle accounts(NewAccounts(state));
    CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!HasAccount(accounts.Get())) {
        log::Line(state + "/login.info holds no account the client can read");
        return {1, false, false, std::nullopt, std::nullopt};
    }
    std::string tables = KeepTables(state, outFolder);
    Session session((fs::path(outFolder) /
                     ("session-" + UtcNow("%Y%m%d-%H%M%S") + (peek ? "-qspeek-" : "-qs-") + std::to_string(number)))
                        .string());
    session.Note(
        std::string(peek ? "watcher Quantum Star peek" : "watcher Quantum Star watch until " + utc::Iso(until)) +
        "; data tables in " + tables);
    // Watch only: no command to the home star or any other.
    tap::SetHomeStarCommandTypes({});
    tap::Begin(&session, Password(accounts.Get()));
    home_live::Begin(app.Get(), outFolder, "Quantum Star watch, " + fs::path(session.Folder()).filename().string(),
                     session.Folder());
    log::Line("connecting for the Quantum Star; recording to " + session.Folder());
    ConnectAndLogIn(app.Get(), accounts.Get(), callbacks);

    Ticker ticker(app.Get());
    // The corporation's member list is asked for once in the star, for the members' Red Star levels (jump costs); the
    // allow list goes back to what it was when the watch ends.
    struct AllowBack {
        std::set<int> before = tap::Allowed();
        ~AllowBack() { tap::Install(before); }
    } allowBack;
    bool askedMembers = peek;
    if (!peek) {
        tap::Install(tap::QuantumWatchTypes());
        qs_view::InstallAllianceHook();
        qs_view::InstallDamageHooks();
        qs_view::TakeDamage();
        qs_view::Count(true);
    }
    std::optional<Seconds> loggedInAt, lastVisit, lastAsk, lastWrite;
    bool sawFlare = false, flareOver = false, inStarNoted = false;
    int writeFailures = 0;
    Ended ended;
    bool peeked = false;
    qs_view::KillTracker tracker;
    Json kills = Json::array();
    std::optional<Seconds> lastTrack;
    while (!stopping && !callbacks.LostReason() && !callbacks.ReloadRequested() && utc::Now() < until && !flareOver &&
           !peeked) {
        ticker.Step();
        Seconds now = ticker.Elapsed();
        if (callbacks.LoggedIn() && !loggedInAt) loggedInAt = now;
        int64_t target = callbacks.QuantumStarId();
        game::Object *current = names::CurrentSolarSystem.Read<game::Object *>(app.Get());
        game::Object *modes = ApplicationModeManager.Read<game::Object *>(app.Get());
        bool inTransition = InTransition.Read<bool>(app.Get());
        bool settled = callbacks.StarsLoaded() > 0 && modes && !inTransition;
        Seconds retry = callbacks.VisitRefused() ? VisitRetryAfterRefusal : VisitRetry;
        int64_t currentId = current ? names::SolarSystemId.Read<int64_t>(current) : 0;
        if (settled && target != 0 && currentId != target && (!lastVisit || now - *lastVisit > retry)) {
            callbacks.SetVisitRefused(false);
            lastVisit = now;
            session.Note("opening star " + std::to_string(target));
            log::Line("opening the Quantum Star " + std::to_string(target));
            game::Invoke([&] { VisitSystem.As<void>()[modes](target); });
        } else if (inTransition && lastVisit && now - *lastVisit > VisitTimeout) {
            game::Invoke([&] { CancelTransition.As<void>()[modes](); });
            callbacks.SetVisitRefused(true);
            log::Line("the Quantum Star did not open within " + std::to_string((int)VisitTimeout.count()) + " s");
        }
        bool needStatus = !callbacks.StatusReceived() || target == 0;
        if (needStatus && loggedInAt && now - *loggedInAt > StatusWait &&
            (!lastAsk || now - *lastAsk > StatusAskEvery)) {
            lastAsk = now;
            Send(app.Get(), NewMessage(messages::AskForWhiteStarStatus));
        }
        bool inStar = settled && current && currentId == target && qs_view::IsQuantumStar(current);
        if (inStar && !askedMembers) {
            askedMembers = true;
            int64_t alliance = game::Call([&] { return qs_view::AllianceOf(current); });
            game::Object *ask = NewMessage(messages::AskForAllianceInfo);
            AskAllianceId.Write<int64_t>(ask, alliance);
            Send(app.Get(), ask);
            log::Line("asked for the corporation's members, for their Red Star levels");
        }
        if (inStar && !peek && (!lastTrack || now - *lastTrack >= TrackEvery)) {
            lastTrack = now;
            try {
                Json found = game::Call([&] { return tracker.Step(current); });
                for (const Json &event : found) kills.push_back(event);
            } catch (const std::exception &error) {
                if (++writeFailures <= 5) log::Line(std::string("LOCAL: the kill tracker failed: ") + error.what());
            }
        }
        if (inStar && (!lastWrite || now - *lastWrite >= WriteEvery)) {
            lastWrite = now;
            if (!inStarNoted && !peek) {
                log::Line("in the Quantum Star; writing its document every minute");
                inStarNoted = true;
            }
            try {
                bool flare = game::Call([&] { return Record(current, outFolder, session.Folder(), kills, ended); });
                if (peek) {
                    peeked = true;
                    continue;
                }
                if (flare && !sawFlare) log::Line("a flare-up is under way");
                if (sawFlare && !flare) {
                    log::Line("the flare-up has ended");
                    flareOver = true;
                }
                sawFlare = sawFlare || flare;
                writeFailures = 0;
            } catch (const std::exception &error) {
                if (++writeFailures <= 5)
                    log::Line(std::string("LOCAL: the Quantum Star document was not written: ") + error.what());
            }
        }
        ::hades::game::Sleep(5ms);
    }

    qs_view::Count(false);
    std::optional<int> reason = callbacks.LostReason();
    bool reload = !reason && callbacks.ReloadRequested();
    session.Note(stopping    ? "watch stopped"
                 : reason    ? "connection lost: " + program::Describe(reason)
                 : reload    ? "client restarting for new data tables"
                 : flareOver ? "the flare-up ended"
                 : peeked    ? "the timers were read"
                             : "the watch's time is up");
    if (reason || reload) {
        ShutDown(app.Get());
    } else {
        Leave(app.Get());
    }
    home_live::End();
    tap::End();
    session.Close();
    ended.lost = reason;
    ended.reload = reload;
    ended.flareOver = flareOver;
    return ended;
}

}  // namespace hades::pilot::qs_watch
