// `home --state <folder> --out <folder> --windows <start>/<end>[,<start>/<end>...]`: watch-only logins to the home
// account's home star, one per window of UTC times (ISO 8601), sending nothing that changes the game (the allow list
// admits no command: tap::HomeStarCommandTypes is empty). Each login is a session folder like any other, so rebuild
// reads it.
//
// It is for watching how the star's random counter (home_star::Counter) moves while a client is in the star, against
// what the server's next save holds: the server ticks the star only while someone is logged in, and at the next login
// sends the save from the last logout with the seconds to fast-forward (LogicMessageSolarSystemDataHandler). So each
// login:
// 1. waits by the wall clock for its window's start; a window whose end has passed is skipped, one already begun
//    starts at once;
// 2. logs in and, once the home star has loaded, logs the counter and when each shipment holder's timer fires next,
//    with whether the holder and its moons (the sources it makes shipments for, LogicShipmentGenerationComponent) are
//    full;
// 3. logs every change of the counter with what rolled it: a shipment holder whose timer fired (its fill, and "all
//    full" when every source was full, the case where the holder rolls and then drops its oldest shipment), an
//    asteroid field grown in a sector, or something else;
// 4. leaves at the window's end and logs the counter then.
// A connection the server ends (out of sync, 104, among them) ends that window's login; the next window still runs. A
// login on another device (103) or another final reason stops the job.
#include "program.hpp"
#include "program_parts.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "home_star.hpp"
#include "session.hpp"
#include "shipment_run.hpp"
#include "tap.hpp"
#include "utc.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <map>
#include <thread>

namespace hades::pilot::program::parts {

namespace {

namespace fs = std::filesystem;
using game::Object;
using namespace objects;
using namespace std::chrono_literals;

const game::ClassName LogicShipmentGenerationComponent{"Logic", "Logic", "LogicShipmentGenerationComponent"};
const game::FieldName NextShipmentTicks{LogicShipmentGenerationComponent, "m_ticksForNextShipment"};
const game::FieldName OwnerPlayerId{names::LogicSolarSystem, "OwnerPlayerId"};
const game::MethodName CanGenerateNow{LogicStaticObject, "CanGenerateShipmentsNow", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName LogicMoon{"Logic", "Logic", "LogicMoon"};
const game::FieldName OrbitingPlanetId{LogicMoon, "m_orbitingPlanetId"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecond{LogicTime, "TicksPerSecond"};

std::string Format(utc::Time time, const char *format) {
    std::time_t seconds =
        std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(time));
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    char text[64];
    std::strftime(text, sizeof text, format, &parts);
    return text;
}

// The account's holders whose shipment timer makes shipments (CanGenerateShipmentsNow); a moon's shipments are made by
// its planet's timer.
game::Refs ShipmentHolders(Object *system) {
    game::Refs holders;
    int64_t owner = OwnerPlayerId.Read<int64_t>(system);
    for (Object *item : StaticObjects(system)) {
        if (Owner(item) == owner && Component(item, LogicShipmentGenerationComponent) &&
            game::CallVirtual<bool>(item, CanGenerateNow)) {
            holders.push_back(item);
        }
    }
    return holders;
}

int TicksToShipment(Object *holder) {
    return NextShipmentTicks.Read<int>(Component(holder, LogicShipmentGenerationComponent));
}

std::map<int, int> ShipmentTimers(Object *system) {
    std::map<int, int> timers;
    for (Object *holder : ShipmentHolders(system)) timers.emplace(ObjectId(holder), TicksToShipment(holder));
    return timers;
}

// "lava_lv1 in hex 1 8/8, moon 8/8 (all full)": the holder and its moons, the sources its timer makes shipments for
// (LogicShipmentGenerationComponent.GetShipmentSourcesAndDestinations).
std::string HolderFill(Object *system, Object *holder) {
    game::Refs sources{holder};
    if (game::IsA(holder, LogicPlanet)) {
        for (Object *item : StaticObjects(system)) {
            if (game::IsA(item, LogicMoon) && OrbitingPlanetId.Read<int>(item) == ObjectId(holder))
                sources.push_back(item);
        }
    }
    bool allFull = std::all_of(sources.begin(), sources.end(), [](Object *source) {
        return MaxShipments(source) > 0 && ShipmentSlotsUsed(source) >= MaxShipments(source);
    });
    std::string moons;
    for (size_t i = 1; i < sources.size(); i++) {
        moons +=
            ", moon " + std::to_string(ShipmentSlotsUsed(sources[i])) + "/" + std::to_string(MaxShipments(sources[i]));
    }
    return ShipmentRun::Describe(system, holder) + " " + std::to_string(ShipmentSlotsUsed(holder)) + "/" +
           std::to_string(MaxShipments(holder)) + moons + (allFull ? " (all full)" : "");
}

std::vector<std::string> DescribeShipmentTimers(Object *system) {
    std::vector<std::pair<utc::Time, game::Ref>> entries;
    utc::Time now = utc::Now();
    for (Object *holder : ShipmentHolders(system)) {
        auto after = std::chrono::duration<double>(TicksToShipment(holder) / (double)TicksPerSecond.Read<int>(nullptr));
        entries.emplace_back(now + std::chrono::duration_cast<utc::Time::duration>(after), holder);
    }
    std::stable_sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::string> lines;
    for (const auto &[at, holder] : entries) {
        lines.push_back("shipment timer of " + HolderFill(system, holder) + " fires next at " + Format(at, "%H:%M:%S") +
                        "Z");
    }
    return lines;
}

game::Refs Sectors(Object *system) {
    game::Refs sectors;
    for (Object *sector :
         ListItems(GridSectors.Read<game::List<Object *> *>(HexGrid.Read<Object *>(system)), "sectors")) {
        if (sector) sectors.push_back(sector);
    }
    return sectors;
}

int FieldCount(Object *sector) { return (int)SortedValues(SortedAsteroidFields.Read<Object *>(sector)).size(); }

// One watch-only login, until `end`. Returns the reason its connection ended before it left, or none.
std::optional<int> HomeWatchVisit(const std::string &state, const std::string &outFolder, int number, utc::Time end,
                                  Callbacks &callbacks) {
    callbacks.Reset();
    game::Handle app(NewApp(state));
    game::Handle accounts(NewAccounts(state));
    CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!HasAccount(accounts.Get())) {
        log::Line((fs::path(state) / "login.info").string() + " holds no account the client can read");
        return 1;
    }
    std::string tables = KeepTables(state, outFolder);
    Session session(
        (fs::path(outFolder) / ("session-" + UtcNow("%Y%m%d-%H%M%S") + "-home-" + std::to_string(number))).string());
    session.Note("watcher watch-only home star login " + std::to_string(number) + ", until " + Format(end, "%H:%M:%S") +
                 "Z; data tables in " + tables);
    tap::Begin(&session, Password(accounts.Get()));
    home_live::Begin(
        app.Get(), outFolder,
        "watch-only login " + std::to_string(number) + "; " + fs::path(session.Folder()).filename().string(),
        session.Folder());
    log::Line("connecting; recording to " + session.Folder());
    ConnectAndLogIn(app.Get(), accounts.Get(), callbacks);

    Ticker ticker(app.Get());
    HomeVisit homeVisit;
    std::optional<int> lostReason, counter;
    std::optional<std::map<int, int>> timers;
    // Each holder's fill before the step: whether a holder was full is decided before its timer fires
    // (LogicShipmentGenerationComponent.GenerateShipments counts the slots used first), and a firing fills it.
    std::optional<std::map<int, std::string>> fills;
    std::optional<objects::RefMap<int>> fields;
    while (!stopping && utc::Now() < end) {
        Object *before = names::CurrentSolarSystem.Read<Object *>(app.Get());
        if (before && counter) {
            timers = ShipmentTimers(before);
            fills.emplace();
            for (Object *holder : ShipmentHolders(before)) (*fills)[ObjectId(holder)] = HolderFill(before, holder);
            fields.emplace();
            for (Object *sector : Sectors(before)) (*fields)[sector] = FieldCount(sector);
        }
        ticker.Step();
        ::hades::game::Sleep(5ms);
        if (auto reason = callbacks.LostReason()) {
            lostReason = reason;
            log::Line(std::string(*reason == 104 ? "PROBLEM: " : "") + "the server ended the login: " +
                      Describe(reason) + (counter ? "; counter " + std::to_string(*counter) + " at the time" : ""));
            break;
        }
        if (callbacks.ReloadRequested()) break;
        Object *system = names::CurrentSolarSystem.Read<Object *>(app.Get());
        Object *player = names::LocalPlayer.Read<Object *>(app.Get());
        if (!callbacks.LoggedIn() || callbacks.StarsLoaded() == 0 || !system || !player) continue;
        if (homeVisit.Underway(app.Get(), system, player, ticker.Elapsed())) continue;
        if (names::SolarSystemId.Read<int64_t>(system) != names::HomeSolarSystemId(player)) {
            log::Line("the client is not in its home star");
            break;
        }
        int now = home_star::Counter(system);
        if (!counter) {
            log::Line("home star loaded: counter " + std::to_string(now) + " after the server's fast-forward");
            for (const std::string &line : DescribeShipmentTimers(system)) log::Line("    " + line);
            counter = now;
            continue;
        }
        if (now == *counter) continue;
        std::vector<std::string> causes;
        if (timers) {
            for (Object *holder : ShipmentHolders(system)) {
                auto was = timers->find(ObjectId(holder));
                if (was == timers->end() || TicksToShipment(holder) <= was->second) continue;
                auto atFiring = fills ? fills->find(ObjectId(holder)) : std::map<int, std::string>::iterator{};
                std::string fill = fills && atFiring != fills->end() ? atFiring->second : HolderFill(system, holder);
                causes.push_back("shipment timer of " + fill);
            }
        }
        if (fields) {
            for (Object *sector : Sectors(system)) {
                auto was = fields->find(sector);
                if (was != fields->end() && FieldCount(sector) > was->second) {
                    causes.push_back(
                        "asteroid grown in hex " +
                        std::to_string(home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector))));
                }
            }
        }
        std::string joined;
        for (const std::string &cause : causes) joined += (joined.empty() ? "" : "; ") + cause;
        log::Line("roll: counter " + std::to_string(*counter) + " -> " + std::to_string(now) + ": " +
                  (causes.empty() ? "no shipment timer or asteroid growth seen" : joined));
        counter = now;
    }
    if (!lostReason) {
        log::Line(std::string("leaving") +
                  (counter ? ": counter " + std::to_string(*counter) : " before the home star loaded"));
        Leave(app.Get());
    } else {
        ShutDown(app.Get());
    }
    home_live::End();
    tap::End();
    session.Close();
    return lostReason;
}

// DateTime.TryParse with AdjustToUniversal, for the ISO 8601 forms --windows takes: a time with no zone is UTC.
std::optional<utc::Time> ParseWindowEnd(std::string text) {
    if (text.size() == 19) text += "Z";
    return utc::ParseIso(text);
}

}  // namespace

int WatchHome(const std::string &state, const std::string &outFolder, const std::string &windowsText,
              Callbacks &callbacks) {
    std::string loginInfo = (fs::path(state) / "login.info").string();
    if (!fs::exists(loginInfo)) {
        log::Line(loginInfo + " is missing: link an account first");
        return 1;
    }
    std::vector<std::pair<utc::Time, utc::Time>> windows;
    size_t at = 0;
    while (true) {
        size_t comma = windowsText.find(',', at);
        std::string window = windowsText.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        size_t slash = window.find('/');
        std::optional<utc::Time> start, end;
        if (slash != std::string::npos && window.find('/', slash + 1) == std::string::npos) {
            start = ParseWindowEnd(window.substr(0, slash));
            end = ParseWindowEnd(window.substr(slash + 1));
        }
        if (!start || !end || *end <= *start) {
            log::Line(
                "--windows takes <start>/<end> pairs of UTC times, such as 2026-11-14T00:55:00Z/2026-11-14T01:15:00Z; "
                "not " +
                window);
            return 2;
        }
        windows.emplace_back(*start, *end);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    std::sort(windows.begin(), windows.end());
    std::string listed;
    for (const auto &[start, end] : windows) {
        listed +=
            (listed.empty() ? "" : ", ") + Format(start, "%m-%d %H:%M:%S") + " to " + Format(end, "%H:%M:%S") + "Z";
    }
    log::Line("watch-only logins: " + listed);
    for (int number = 1; number <= (int)windows.size() && !stopping; number++) {
        auto [start, end] = windows[number - 1];
        if (utc::Now() >= end) {
            log::Line("LOCAL: window " + std::to_string(number) + " (" + Format(start, "%H:%M:%S") + " to " +
                      Format(end, "%H:%M:%S") + "Z) had passed when it was reached; skipped");
            continue;
        }
        if (utc::Now() < start) {
            log::Line("window " + std::to_string(number) + ": logging in at " + Format(start, "%m-%d %H:%M:%S") + "Z");
            Wait(std::chrono::duration_cast<Seconds>(start - utc::Now()));
            if (stopping) break;
        } else {
            double late = std::chrono::duration<double>(utc::Now() - start).count();
            log::Line("LOCAL: window " + std::to_string(number) + " begins " +
                      std::to_string((int64_t)std::round(late)) + " s late");
        }
        std::optional<int> reason = HomeWatchVisit(state, outFolder, number, end, callbacks);
        if (!reason && callbacks.ReloadRequested() && utc::Now() < end) {
            log::Line("connecting again with the server's data tables");
            number--;
            continue;
        }
        if (IsFinal(reason)) {
            log::Line("stopping: " + Describe(reason));
            return 1;
        }
    }
    log::Line("watch-only logins done");
    return 0;
}

}  // namespace hades::pilot::program::parts
