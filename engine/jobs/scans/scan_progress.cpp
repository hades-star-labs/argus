#include "scan_plan.hpp"

#include "artifact_trip.hpp"
#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "log.hpp"
#include "mining.hpp"
#include "service_state.hpp"
#include "shipment_duty.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

// The scan's progress as the service and the dashboards read it, the strategic artifact's brake kept in the state
// folder, and the holds on planning (scan_plan.hpp).
namespace hades::pilot::scan {

namespace {

using namespace objects;

std::string Joined(const std::vector<std::string> &parts, const std::string &between) {
    std::string text;
    for (size_t i = 0; i < parts.size(); i++) text += (i ? between : "") + parts[i];
    return text;
}

}  // namespace

// ---- ScanProgress ---------------------------------------------------------------------------------------------------

std::vector<utc::Time> ScanProgress::Actions() const {
    std::vector<utc::Time> actions;
    if (StartAt) actions.push_back(*StartAt);
    if (Brake) {
        actions.push_back(Brake->StartBy);
        actions.push_back(Brake->PickupAt);
    }
    return actions;
}

std::optional<utc::Time> ScanProgress::ActionAt(utc::Time now) const {
    std::optional<utc::Time> next;
    for (utc::Time at : Actions()) {
        if (at > now && (!next || at < *next)) next = at;
    }
    return next;
}

void ScanProgress::Note(const ScanPlan &plan, int now) {
    utc::Time at = utc::Now();
    int perSecond = TicksPerSecond();
    auto seconds = [&](int ticks) { return (ticks - (now - plan.Tick)) / (double)perSecond; };
    RollsAt.clear();
    for (int roll : plan.RollTicks) {
        utc::Time time = utc::AddSeconds(at, seconds(roll));
        if (time > at) RollsAt.push_back(time);
    }
    FinishAt = plan.Chosen ? std::optional(utc::AddSeconds(at, seconds(plan.Chosen->FinishTick))) : std::nullopt;
    StartAt = plan.Started || !plan.Chosen || !plan.Chosen->StartTick
                  ? std::nullopt
                  : std::optional(utc::AddSeconds(at, seconds(*plan.Chosen->StartTick)));
    NotedAt = at;
    CounterAtNote = plan.ExpectedCounter(now);
    PlannedCounter = plan.Chosen ? std::optional(plan.Counter + plan.Chosen->Rolls) : std::nullopt;
    ScanTime = plan.Started ? std::nullopt : std::optional(utc::Seconds(plan.ScanTicks / (double)perSecond));
    NaturalFinish = plan.Started ? std::optional(utc::AddSeconds(at, seconds(plan.ScanTicks))) : std::nullopt;
    EarliestStart = plan.Started ? std::nullopt : std::optional(utc::AddSeconds(at, seconds(plan.EarliestStart)));
}

std::vector<ScanProgress::Window> ScanProgress::Windows(int span) const {
    std::vector<Window> rows;
    if (!PlannedCounter) return rows;
    int planned = *PlannedCounter;
    for (int offset = -span; offset <= span; offset++) {
        int rolls = planned + offset - CounterAtNote;
        if (rolls < 0 || rolls > (int)RollsAt.size()) continue;
        rows.push_back({offset, planned + offset, rolls == 0 ? NotedAt : RollsAt[rolls - 1],
                        rolls < (int)RollsAt.size() ? std::optional(RollsAt[rolls]) : std::nullopt});
    }
    return rows;
}

std::optional<std::vector<std::optional<int>>> ScanProgress::ReachAround(utc::Time now,
                                                                         const std::function<int(int)> &crystalsFor,
                                                                         int span) const {
    if (!PlannedCounter) return std::nullopt;
    int planned = *PlannedCounter;
    // TimeSpan.FromSeconds(MarginTicks / TicksPerSecond): whole milliseconds on .NET before 7, exact ticks since.
    utc::Ticks margin = utc::Seconds(MarginTicks() / (double)TicksPerSecond());
    std::vector<std::optional<int>> reach(2 * span + 1);
    for (int offset = -span; offset <= span; offset++) {
        int rolls = planned + offset - CounterAtNote;
        if (rolls < 0 || rolls > (int)RollsAt.size()) continue;
        utc::Time opens = (rolls == 0 ? NotedAt : RollsAt[rolls - 1]) + margin;
        std::optional<utc::Time> closes =
            rolls < (int)RollsAt.size() ? std::optional(RollsAt[rolls] - margin) : std::nullopt;
        auto beforeClose = [&](utc::Time time) { return !closes || time <= *closes; };
        utc::Time from = opens > now ? opens : now;
        if (!beforeClose(from)) continue;
        utc::Time naturalFinish;
        if (NaturalFinish) {
            naturalFinish = *NaturalFinish;
        } else if (ScanTime) {
            // Not started: it starts from now on, and not before its scanner is ready.
            utc::Time startFrom = EarliestStart && *EarliestStart > now ? *EarliestStart : now;
            if (startFrom > from) from = startFrom;
            if (!beforeClose(from)) continue;
            if (beforeClose(startFrom + *ScanTime)) {
                reach[offset + span] = 0;
                continue;
            }
            naturalFinish = startFrom + *ScanTime;
        } else {
            continue;
        }
        if (naturalFinish >= from && beforeClose(naturalFinish)) {
            reach[offset + span] = 0;
            continue;
        }
        if (naturalFinish < from) continue;
        double late = std::chrono::duration<double>(naturalFinish - *closes).count();
        int crystals = crystalsFor((int)std::ceil(late));
        reach[offset + span] = crystals > MaxSpeedUpCrystals ? std::nullopt
                               : crystals > Crystals         ? std::optional(NotEnoughCrystals)
                                                             : std::optional(crystals);
    }
    if (!NaturalFinish && Credits < ScanCost) {
        for (auto &entry : reach) entry = entry ? std::optional(NeedsCredits) : std::nullopt;
    }
    return reach;
}

std::optional<std::vector<std::optional<int>>> ScanProgress::ReachWithLevers(utc::Time now,
                                                                             const std::function<int(int)> &crystalsFor,
                                                                             int span) const {
    auto reach = ReachAround(now, crystalsFor, span);
    if (!reach || !PlannedCounter) return reach;
    int planned = *PlannedCounter;
    auto can = [&](const char *lever, int counter) {
        return std::any_of(Levers.begin(), Levers.end(), [&](const LeverOption &option) {
            return option.Lever == lever && option.Counter == counter && option.Until > now;
        });
    };
    for (int offset = -span; offset <= span; offset++) {
        auto &entry = (*reach)[offset + span];
        if (entry != std::optional<int>(0)) {
            entry = can(LeverBrake, planned + offset)   ? std::optional(ByBrake)
                    : can(LeverMiner, planned + offset) ? std::optional(ByMiner)
                                                        : entry;
        }
    }
    return reach;
}

std::optional<ScanProgress::Room> ScanProgress::LeverRoom(utc::Time now) const {
    if (!LeversAt || !PlannedCounter) return std::nullopt;
    int planned = *PlannedCounter;
    auto most = [&](const char *lever, int sign) {
        int best = 0;
        bool any = false;
        for (const LeverOption &option : Levers) {
            if (option.Until <= now || option.Lever != lever) continue;
            int rolls = sign * (option.Counter - planned);
            if (rolls > 0) {
                best = any ? std::max(best, rolls) : rolls;
                any = true;
            }
        }
        return any ? best : 0;
    };
    return Room{most(LeverBrake, -1), most(LeverBrake, 1), most(LeverMiner, 1)};
}

std::vector<std::pair<int, LeverOption>> ScanProgress::LeversAround(utc::Time now, int span) const {
    std::vector<std::pair<int, LeverOption>> around;
    if (!PlannedCounter) return around;
    int planned = *PlannedCounter;
    for (const LeverOption &option : Levers) {
        if (option.Until > now && std::abs(option.Counter - planned) <= span) {
            around.push_back({option.Counter - planned, option});
        }
    }
    return around;
}

// ---- The brake in the state folder --------------------------------------------------------------------------------

std::string BrakeJson(const artifact_brake::Plan &brake) {
    service::Json parks = service::Json::array();
    for (const auto &park : brake.Parks) {
        service::Json one;
        one["PlanetId"] = park.PlanetId;
        one["ArtifactUid"] = park.ArtifactUid;
        one["Firings"] = park.Firings;
        parks.push_back(one);
    }
    service::Json json;
    json["TransportId"] = brake.TransportId;
    json["Parks"] = parks;
    json["ParkBy"] = utc::Iso(brake.ParkBy);
    json["PickupAt"] = utc::Iso(brake.PickupAt);
    json["StartBy"] = utc::Iso(brake.StartBy);
    json["Firings"] = brake.Firings();
    return json.dump();
}

std::optional<artifact_brake::Plan> BrakeFromJson(const std::string &text) {
    service::Json json = service::Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;
    try {
        artifact_brake::Plan brake;
        brake.TransportId = json.value("TransportId", 0);
        if (json.contains("Parks") && json["Parks"].is_array()) {
            for (const auto &park : json["Parks"]) {
                brake.Parks.push_back(
                    {park.value("PlanetId", 0), park.value("ArtifactUid", 0), park.value("Firings", 0)});
            }
        }
        auto time = [&](const char *name) {
            if (!json.contains(name)) return utc::Time{};
            auto parsed = utc::ParseIso(json[name].get<std::string>());
            if (!parsed) throw std::invalid_argument("not a date");
            return *parsed;
        };
        brake.ParkBy = time("ParkBy");
        brake.PickupAt = time("PickupAt");
        brake.StartBy = time("StartBy");
        return brake;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void StartBrake(const std::string &state, ScanProgress &progress, const artifact_brake::Plan &brake) {
    progress.Brake = brake;
    shipment_plan::reserved::Add(brake.TransportId);
    std::ofstream file(state + "/" + BrakeFile, std::ios::trunc);
    file << BrakeJson(brake);
    if (!file) throw std::runtime_error(std::string("could not write ") + BrakeFile);
}

void EndBrake(const std::string &state, ScanProgress &progress) {
    if (progress.Brake) shipment_plan::reserved::Remove(progress.Brake->TransportId);
    progress.Brake.reset();
    std::error_code ignored;
    std::filesystem::remove(state + "/" + BrakeFile, ignored);
}

std::optional<artifact_brake::Plan> LoadBrake(const std::string &state) {
    std::ifstream file(state + "/" + BrakeFile);
    if (!file) return std::nullopt;
    std::stringstream text;
    text << file.rdbuf();
    return BrakeFromJson(text.str());
}

// ---- Holds ----------------------------------------------------------------------------------------------------------

// The user's rule: an artifact that lands on one of the account's holders goes to the research station before
// anything else. Its planet gets its counter rolls back once the artifact is aboard, so a plan made while a trip is
// about to fetch it counts those rolls lost. While the shipment duty will fetch one (ShipmentDuty::WillFetch, asked
// when the artifacts waiting change and every RecheckEvery), Step says to hold planning. The hold ends once no
// artifact waits, once no trip can take those waiting with the duty idle, or once FetchWait has passed; artifacts
// given up on are never held for again.
bool FetchHold::Step(Object *system, Object *player, ShipmentDuty *shipping, utc::Time now) {
    constexpr utc::Ticks RecheckEvery = utc::Seconds(5);
    std::vector<std::pair<game::Ref, game::Ref>> waiting;
    if (shipping) {
        for (auto &item : artifact_trip::OnHolders(system, names::PlayerId(player))) {
            if ((!strategic_artifact::Is(item.second) || shipment_plan::reserved::Count() == 0) &&
                !givenUp_.count(ShipmentUid(item.second))) {
                waiting.push_back(item);
            }
        }
    }
    if (waiting.empty()) {
        if (since_) log::Line("no artifact waits on the planets or moons now: planning");
        since_.reset();
        seen_.reset();
        return false;
    }
    std::vector<std::string> places;
    for (auto &[holder, artifact] : waiting) {
        std::string place = ShipmentRun::Describe(system, holder);
        if (std::find(places.begin(), places.end(), place) == places.end()) places.push_back(place);
    }
    std::string where = Joined(places, ", ");
    std::set<int> uids;
    for (auto &[holder, artifact] : waiting) uids.insert(ShipmentUid(artifact));
    if (!seen_ || uids != *seen_ || now - checkedAt_ >= RecheckEvery) {
        seen_ = uids;
        checkedAt_ = now;
        bool coming = shipping->WillFetch(system, player);
        if (!since_ && coming) {
            since_ = now;
            log::Line("an artifact waits on " + where +
                      ": a trip takes it to the research station first, and the plan waits until it is aboard");
        } else if (!coming && !shipping->Busy()) {
            GiveUp(waiting, since_ ? std::optional<std::string>("no trip can take the artifact on " + where +
                                                                " now: planning with it there")
                                   : std::nullopt);
            return false;
        }
    }
    if (!since_) return false;
    if (now - *since_ >= FetchWait) {
        GiveUp(waiting, "the artifact on " + where + " is still there after " +
                            dotnet::Whole(std::chrono::duration<double, std::ratio<60>>(FetchWait).count()) +
                            " min: planning with it there");
        return false;
    }
    return true;
}

void FetchHold::GiveUp(const std::vector<std::pair<game::Ref, game::Ref>> &waiting,
                       const std::optional<std::string> &line) {
    if (line) log::Line(*line);
    for (auto &[holder, artifact] : waiting) givenUp_.insert(ShipmentUid(artifact));
    since_.reset();
}

bool PlanWait::Hold(bool due, bool busy, utc::Time now) {
    if (!due || !busy) {
        since_.reset();
        over_ = false;
        return false;
    }
    if (!since_) {
        since_ = now;
        log::Line("a plan is due: it waits for the shipment work under way");
    }
    if (now - *since_ < HoldLimit) return true;
    if (!over_) {
        log::Line("the shipment work is still under way after " +
                  dotnet::Whole(std::chrono::duration<double, std::ratio<60>>(HoldLimit).count()) +
                  " min: planning now");
        over_ = true;
    }
    return false;
}

void RollFreeze::Surprise(const std::string &why, utc::Time now, mining::MiningDuty *mining) {
    until_ = now + Grace;
    why_ = why;
    if (mining) mining->SetMore(false);
    log::Line("surprise: " + why + "; the Miner is held stopped until " + utc::HourMinute(*until_) +
              "Z, and the plan is made again then");
}

bool RollFreeze::Ended(utc::Time now) {
    if (!until_ || now < *until_) return false;
    until_.reset();
    why_.reset();
    return true;
}

std::optional<bool> SteerMiner(bool requestMining, const ScanPlan &plan, mining::MiningDuty *mining,
                               std::optional<bool> atWork, std::optional<int> target, RollFreeze &freeze) {
    if (!requestMining) return atWork;
    utc::Time now = utc::Now();
    if (plan.Mining && atWork == std::optional<bool>(false)) {
        freeze.Surprise("the plan now needs the Miner the last plan had stopped", now, mining);
    }
    bool held = plan.Mining && freeze.Holds(now);
    if (std::optional<bool>(plan.Mining) != atWork && target) {
        std::string steerTo = std::to_string(*target);
        log::Line(plan.Mining ? "the counter falls short of " + steerTo + " by the finish with the Miner stopped: " +
                                    (held ? "the Miner is needed, but the surprise hold keeps it stopped until " +
                                                utc::HourMinute(*freeze.Until()) + "Z"
                                          : std::string("the Miner keeps at work"))
                              : "the counter reaches " + steerTo +
                                    " by the finish with the Miner stopped now: stopping the Miner" +
                                    (mining ? "" : " (not in a dry run)"));
    }
    if (mining) mining->SetMore(plan.Mining && !held);
    return plan.Mining;
}

}  // namespace hades::pilot::scan
