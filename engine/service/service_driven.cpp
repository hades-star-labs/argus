// `serve` (service.hpp): argus-service asks for each piece of work over the control link (protocol/README.md); the
// pilot does it on its main thread, one at a time, and answers when it is over. Reads, duty switches, notes and a stop
// are answered at once.
#include "control_link.hpp"
#include "home_live.hpp"
#include "log.hpp"
#include "mining.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "orders.hpp"
#include "qs_watch.hpp"
#include "ws_watch.hpp"
#include "service.hpp"
#include "service_parts.hpp"
#include "shipment_duty.hpp"
#include "tap.hpp"

#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace hades::pilot::service {

namespace {

using namespace parts;
using namespace std::chrono_literals;

struct Work {
    Json id;
    std::string op;
    Json ask;
};

std::mutex workLock;
std::optional<Work> pending;
std::string busy;  // the work under way, or empty
// The mining duty as last switched; a visit in a flare-up's run-up gives the Miner no new program, and then it is
// set back to this.
bool dutyMining = true;

Json Iso(std::optional<Time> time) { return time ? Json(utc::Iso(*time)) : Json(); }

Time ReadTime(const Json &ask, const char *name) {
    std::optional<Time> time = utc::ParseIso(ask.at(name).get<std::string>());
    if (!time) throw std::invalid_argument(std::string("\"") + name + "\" is not a time");
    return *time;
}

// Why a connection ended, as the service's lines say it, and whether it ended for good (a refusal).
Json Ending(std::optional<int> reason) {
    return {{"reason", reason ? Json(*reason) : Json()},
            {"why", program::Describe(reason)},
            {"refusal", program::parts::IsRefusal(reason)}};
}

// What the service reads to decide: whether the pilot is in the game, whether a shipment run is flying, the scan's
// progress, and the metrics' alerts and steering.
Json Progress() {
    ::hades::game::LockGuard guard(lock);
    Time now = utc::Now();
    Json progress = {{"inGame", inGame.load()}};
    ShipmentDuty *shipping = program::parts::activeShipping.load();
    progress["flying"] = shipping != nullptr && shipping->Flying();
    Json scanned;
    {
        ::hades::game::LockGuard progressGuard(::hades::pilot::scan::progressLock);
        if (scan) {
            Json rolls = Json::array();
            for (Time roll : scan->RollsAt) rolls.push_back(utc::Iso(roll));
            scanned = {{"started", scan->Started},
                       {"revealed", scan->Revealed},
                       {"planned", scan->Planned ? Json(*scan->Planned) : Json()},
                       {"rollsAt", rolls},
                       {"finishAt", Iso(scan->FinishAt)},
                       {"actionAt", Iso(scan->ActionAt(now))},
                       {"brake", scan->Brake ? Json{{"parkBy", utc::Iso(scan->Brake->ParkBy)},
                                                    {"pickupAt", utc::Iso(scan->Brake->PickupAt)}}
                                             : Json()}};
        }
    }
    progress["scan"] = scanned;
    progress["alerts"] = Alerts();
    progress["steering"] = Steering(now);
    return progress;
}

void Duties(const Json &ask) {
    ::hades::game::LockGuard guard(lock);
    dutyMining = ask.at("mining").get<bool>();
    if (busy.empty()) program::parts::miningOn = dutyMining;
    program::parts::drones = ask.at("drones").get<bool>();
    program::parts::research = ask.at("research").get<bool>();
    mining::reserve = std::max(0, ask.at("reserve").get<int>());
}

// A duty now, while logged in (the overlay's buttons); the service answers the rest itself.
Json Force(const std::string &action) {
    if (!inGame) throw std::invalid_argument("not in the game");
    if (action == "mining") {
        return {{"note", "a visit is under way, and it gives the Miner a program whenever an asteroid holds hydrogen"}};
    }
    ShipmentDuty *shipping = program::parts::activeShipping.load();
    if (!shipping) throw std::invalid_argument("shipments are switched off");
    if (action == "shipments") {
        shipping->AskCheck();
        return {{"note", "a shipment check now"}};
    }
    if (action == "artifacts") {
        shipping->AskTrip();
        return {{"note", "an artifact trip now, if one can fly"}};
    }
    throw std::invalid_argument("the action is mining, shipments or artifacts");
}

std::optional<Json> Answer(const std::string &op, const Json &ask) {
    if (op == "progress") return Progress();
    if (op == "duties") {
        Duties(ask);
        return Json::object();
    }
    if (op == "stop") {
        std::lock_guard guard(workLock);
        if (!busy.empty()) program::parts::stopping = true;
        return Json{{"stopping", !busy.empty()}};
    }
    if (op == "force") return Force(ask.at("action").get<std::string>());
    if (op == "order") {
        if (!inGame) throw std::invalid_argument("not in the game");
        Json answer = orders::Carry(ask.at("order"), std::chrono::seconds(10));
        if (answer.contains("error")) throw std::invalid_argument(answer["error"].get<std::string>());
        return answer;
    }
    if (op == "note") {
        log::Line(ask.at("line").get<std::string>());
        return Json::object();
    }
    if (op == "scan-end") {
        // The scan is over (kept, for its alerts) or cancelled (dropped).
        ::hades::game::LockGuard guard(lock);
        lastScan = ask.value("kept", false) ? scan : nullptr;
        scan = nullptr;
        home_live::SetPlannedScan(std::nullopt);
        return Json::object();
    }
    if (op == "visit" || op == "scan" || op == "watch") {
        std::lock_guard guard(workLock);
        if (!busy.empty() || pending)
            throw std::invalid_argument("work is under way: " + (busy.empty() ? pending->op : busy));
        pending = Work{ask.at("id"), op, ask};
        return std::nullopt;
    }
    throw std::invalid_argument("no operation " + op);
}

Json Visit(const std::string &state, const std::string &outFolder, const Json &ask, bool dryRun, Callbacks &callbacks) {
    bool mining = ask.value("mining", true), shipments = ask.value("shipments", true), prep = ask.value("prep", false);
    tap::SetHomeStarCommandTypes(dryRun ? tap::Commands{} : tap::MineCommands);
    inGame = true;
    program::parts::miningOn = mining && !prep;
    std::optional<int> reason = program::parts::MineVisitOnce(state, outFolder, ask.at("number").get<int>(), dryRun,
                                                              mining && !prep, shipments, callbacks);
    {
        ::hades::game::LockGuard guard(lock);
        program::parts::miningOn = dutyMining;
    }
    inGame = false;
    program::parts::activeShipping = nullptr;
    home_live::Rewrite();
    Json answer = Ending(reason);
    answer["reload"] = !reason && callbacks.ReloadRequested();
    return answer;
}

Json Scan(const std::string &state, const std::string &outFolder, const Json &ask, bool dryRun, Callbacks &callbacks) {
    ScanSettings settings = ScanSettingsFrom(ask.at("settings"));
    std::shared_ptr<::hades::pilot::scan::ScanProgress> progress;
    {
        ::hades::game::LockGuard guard(lock);
        if (!scan) scan = std::make_shared<::hades::pilot::scan::ScanProgress>();
        lastScan = nullptr;
        progress = scan;
    }
    ScanStretched stretch =
        ScanStretch(state, outFolder, settings, ask.value("shipments", true), progress, dryRun, callbacks);
    Json answer = Ending(stretch.stopReason);
    answer["result"] = stretch.result;
    answer["revealed"] = stretch.revealed;
    answer["interrupted"] = stretch.interrupted;
    return answer;
}

Json Watch(const std::string &state, const std::string &outFolder, const Json &ask, Callbacks &callbacks) {
    inGame = true;
    qs_watch::Ended ended =
        ask.value("white", false)
            ? ws_watch::Watch(state, outFolder, ask.at("number").get<int>(), ReadTime(ask, "until"), callbacks)
            : qs_watch::Watch(state, outFolder, ask.at("number").get<int>(), ReadTime(ask, "until"), callbacks,
                              ask.value("peek", false));
    inGame = false;
    home_live::Rewrite();
    Json answer = Ending(ended.lost);
    answer["reload"] = ended.reload;
    answer["flareOver"] = ended.flareOver;
    answer["timers"] = ended.timers ? Json::array({ended.timers->first, ended.timers->second}) : Json();
    answer["timersAt"] = Iso(ended.timersAt);
    return answer;
}

}  // namespace

std::optional<Json> parts::DrivenAnswer(const std::string &op, const Json &ask) { return Answer(op, ask); }

void TestClearDrivenWork() {
    std::lock_guard guard(workLock);
    pending.reset();
    busy.clear();
}

int Serve(const std::string &state, const std::string &outFolder, bool dryRun, Callbacks &callbacks, int controlFd) {
    using program::parts::shutdown;
    link::Start(controlFd, Answer);
    log::Line("the pilot is up, driven over the control link on descriptor " + std::to_string(controlFd) +
              (dryRun ? ", dry run" : ""));
    while (!shutdown) {
        std::optional<Work> work;
        {
            std::lock_guard guard(workLock);
            if (pending) {
                work = std::move(pending);
                pending.reset();
                busy = work->op;
            }
        }
        if (!work) {
            ::hades::game::Sleep(100ms);
            continue;
        }
        program::parts::stopping = false;
        try {
            Json answer = work->op == "visit"  ? Visit(state, outFolder, work->ask, dryRun, callbacks)
                          : work->op == "scan" ? Scan(state, outFolder, work->ask, dryRun, callbacks)
                                               : Watch(state, outFolder, work->ask, callbacks);
            link::Reply(work->id, answer);
        } catch (const std::exception &error) {
            log::Line(std::string("LOCAL: the ") + work->op + " failed: " + error.what());
            link::Refuse(work->id, error.what());
        }
        std::lock_guard guard(workLock);
        busy.clear();
    }
    log::Line("the pilot is stopping");
    home_live::Rewrite();
    return 0;
}

}  // namespace hades::pilot::service
