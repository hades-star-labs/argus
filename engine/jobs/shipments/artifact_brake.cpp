#include "artifact_brake.hpp"

#include "artifact_trip.hpp"
#include "game_names.hpp"
#include "home_star.hpp"
#include "rules.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>

namespace hades::pilot::artifact_brake {

namespace {

using namespace objects;
using game::Object;
namespace plan = shipment_plan;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecondField{LogicTime, "TicksPerSecond"};
const game::ClassName ShipmentGeneration{"Logic", "Logic", "LogicShipmentGenerationComponent"};
const game::FieldName TicksForNext{ShipmentGeneration, "m_ticksForNextShipment"};
const game::MethodName GetShipmentGenerationPeriod{LogicGameObject, "GetShipmentGenerationPeriod", 1};
const game::MethodName CanGenerateShipmentsNow{LogicGameObject, "CanGenerateShipmentsNow", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName HydrogenCostCommand{"Logic", "Logic", "LogicHydrogenFPCostCommand"};
const game::FieldName HydrogenCost{HydrogenCostCommand, "m_hydrogenCostFP3"};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName SystemTick{names::LogicSolarSystem, "Tick", 0};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};

game::Refs Carried(Object *ship) {
    auto *jobs = CarriedJobs(ship);
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

int StrategicCount(Object *ship) {
    int count = 0;
    for (Object *job : Carried(ship)) count += strategic_artifact::Is(job) ? 1 : 0;
    return count;
}

struct Counted {
    game::Ref Planet;
    std::vector<int> Firings;
    int Blocked;
};

// Every set of `count` planets, in object ID order, whose blocked firings add up to `surplus`, each given to `visit`
// until it returns true.
bool Combinations(const std::vector<Counted> &planets, int count, int surplus,
                  const std::function<bool(const std::vector<Counted> &)> &visit) {
    std::vector<Counted> chosen;
    std::function<bool(int, int, int)> from = [&](int start, int left, int need) {
        if (left == 0) return need == 0 && visit(chosen);
        for (int index = start; index <= (int)planets.size() - left; index++) {
            if (planets[index].Blocked > need) continue;
            chosen.push_back(planets[index]);
            if (from(index + 1, left - 1, need - planets[index].Blocked)) return true;
            chosen.pop_back();
        }
        return false;
    };
    return from(0, count, surplus);
}

// The planets of a set as the copy's own objects.
std::vector<std::pair<game::Ref, int>> Relocate(Object *copy, const std::vector<std::pair<game::Ref, int>> &visits) {
    std::vector<std::pair<game::Ref, int>> moved;
    for (auto &[planet, uid] : visits) moved.push_back({StaticObject(copy, ObjectId(planet)), uid});
    return moved;
}

}  // namespace

int TicksPerSecond() { return TicksPerSecondField.Read<int>(nullptr); }

int Plan::Firings() const {
    int total = 0;
    for (const Park &park : Parks) total += park.Firings;
    return total;
}

std::vector<int> Firings(Object *planet, int ticks) {
    std::vector<int> firings;
    Object *timer = Component(planet, ShipmentGeneration);
    int period = game::CallVirtual<int>(planet, GetShipmentGenerationPeriod, -1) * TicksPerSecond();
    if (!timer || period <= 0) return firings;
    for (int at = std::max(1, TicksForNext.Read<int>(timer)); at <= ticks; at += period) firings.push_back(at);
    return firings;
}

Object *BlockShip(Object *system, int64_t playerId) {
    Object *best = nullptr;
    int bestCount = 0;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) != playerId || !strategic_artifact::Aboard(ship)) continue;
        int count = StrategicCount(ship);
        if (!best || count > bestCount || (count == bestCount && ObjectId(ship) < ObjectId(best))) {
            best = ship;
            bestCount = count;
        }
    }
    return best;
}

std::optional<Plan> Choose(Object *system, Object *player, int surplus, int finishTicks, utc::Time now) {
    int64_t playerId = game::Run<int64_t>(GetPlayerId, player);
    Object *transport = BlockShip(system, playerId);
    game::Refs artifacts;
    if (transport) {
        for (Object *job : Carried(transport)) {
            if (strategic_artifact::Is(job)) artifacts.push_back(job);
        }
    }
    if (artifacts.empty() || surplus <= 0) return std::nullopt;
    const int tps = TicksPerSecond();
    int around = (int)std::chrono::duration<double>(AroundFiring).count() * tps;
    int slots = 0;
    for (Object *item : artifacts) slots = std::max(slots, SlotsUsed(item));
    std::vector<std::pair<game::Ref, std::vector<int>>> planets;
    for (Object *item : StaticObjects(system)) {
        if (!game::IsA(item, LogicPlanet) || Owner(item) != playerId) continue;
        if (!game::CallVirtual<bool>(item, CanGenerateShipmentsNow)) continue;
        if (FreeOutpostCapacity(item) < slots + 1) continue;
        if (!Route(system, playerId, transport, {{item, ShipmentUid(artifacts[0])}}, true)) continue;
        planets.push_back({item, Firings(item, finishTicks)});
    }
    std::map<std::string, std::optional<std::pair<Flight, Flight>>> flown;
    auto rounds = [&](const game::Refs &set) {
        std::string key;
        for (Object *planet : set) key += (key.empty() ? "" : ",") + std::to_string(ObjectId(planet));
        auto found = flown.find(key);
        if (found != flown.end()) return found->second;
        std::vector<std::pair<game::Ref, int>> visits;
        for (size_t index = 0; index < set.size(); index++)
            visits.push_back({set[index], ShipmentUid(artifacts[index])});
        Object *copy = home_star::Copy(system);
        game::Handle kept(copy);
        std::optional<Flight> park =
            Fly(copy, player,
                Route(copy, playerId, objects::Ship(copy, ObjectId(transport)), Relocate(copy, visits), true));
        std::optional<Flight> pickup;
        if (park) {
            pickup =
                Fly(copy, player,
                    Route(copy, playerId, objects::Ship(copy, ObjectId(transport)), Relocate(copy, visits), false));
        }
        std::optional<std::pair<Flight, Flight>> result;
        if (park && pickup) result = std::pair<Flight, Flight>{*park, *pickup};
        flown[key] = result;
        return result;
    };
    std::vector<int> pickups;
    for (auto &[planet, firings] : planets) {
        for (int at : firings) pickups.push_back(at + around);
    }
    std::sort(pickups.begin(), pickups.end());
    pickups.erase(std::unique(pickups.begin(), pickups.end()), pickups.end());
    for (int pickup : pickups) {
        std::vector<Counted> counted;
        for (auto &[planet, firings] : planets) {
            int blocked =
                (int)std::count_if(firings.begin(), firings.end(), [&](int at) { return at <= pickup - around; });
            if (blocked > 0) counted.push_back({planet, firings, blocked});
        }
        std::optional<Plan> chosen;
        for (int count = 1; count <= std::min((int)artifacts.size(), (int)counted.size()) && !chosen; count++) {
            Combinations(counted, count, surplus, [&](const std::vector<Counted> &set) {
                game::Refs planetsOfSet;
                for (const Counted &entry : set) planetsOfSet.push_back(entry.Planet);
                auto flownRounds = rounds(planetsOfSet);
                if (!flownRounds) return false;
                auto [park, round] = *flownRounds;
                // Each planet's blocked firings are exactly those between the park round's end and the pickup: none may
                // fall while either round could still be under way, nor the pickup round reach the finish.
                bool clean = pickup + round.Ticks + around <= finishTicks &&
                             std::all_of(set.begin(), set.end(), [&](const Counted &entry) {
                                 return std::none_of(entry.Firings.begin(), entry.Firings.end(), [&](int at) {
                                     return at <= park.Ticks + around ||
                                            (at > pickup - around && at <= pickup + round.Ticks + around);
                                 });
                             });
                if (!clean) return false;
                Plan made;
                made.TransportId = ObjectId(transport);
                for (size_t index = 0; index < set.size(); index++) {
                    made.Parks.push_back(
                        {ObjectId(set[index].Planet), ShipmentUid(artifacts[index]), set[index].Blocked});
                }
                // Parked by a minute before the first firing to block; the park round itself starts at once.
                int parkBy = set[0].Firings.at(0);
                for (const Counted &entry : set) parkBy = std::min(parkBy, entry.Firings.at(0));
                parkBy -= around;
                made.ParkBy = utc::AddSeconds(now, parkBy / (double)tps);
                made.PickupAt = utc::AddSeconds(now, pickup / (double)tps);
                made.StartBy = utc::AddSeconds(now, (parkBy - park.Ticks) / (double)tps);
                chosen = made;
                return true;
            });
        }
        if (chosen) return chosen;
    }
    return std::nullopt;
}

std::optional<Flight> Fly(Object *copy, Object *player, const std::optional<plan::Result> &route) {
    if (!route) return std::nullopt;
    int64_t fuel = 0;
    bool failed = false;
    auto toCopy = home_star::CopySender(copy, player);
    ShipmentRun run(
        *route,
        [&](Object *command) {
            bool sent = toCopy(command);
            if (sent && game::IsA(command, WaypointCommand)) fuel += HydrogenCost.Read<int>(command);
            return sent;
        },
        [] { return FlightPause; },
        [&](const std::string &line) { failed |= line.rfind("PROBLEM:", 0) == 0 || line.rfind("LOCAL:", 0) == 0; },
        utc::Ticks(0));
    const int tps = TicksPerSecond();
    for (int tick = 1; tick <= 3600 * tps; tick++) {
        game::Run<void>(SystemTick, copy);
        run.Step(copy, utc::Seconds(tick / (double)tps));
        if (run.Done()) {
            if (failed || !run.StoodDown().empty()) return std::nullopt;
            return Flight{tick, fuel};
        }
    }
    return std::nullopt;
}

std::optional<plan::Result> Route(Object *system, int64_t playerId, Object *ship,
                                  const std::vector<std::pair<game::Ref, int>> &visits, bool park) {
    game::Refs nodes;
    for (Object *item : StaticObjects(system)) {
        if (artifact_trip::IsHolder(item, playerId)) nodes.push_back(item);
    }
    int holderCount = (int)nodes.size();
    auto nodeOf = [&](int objectId) {
        for (size_t i = 0; i < nodes.size(); i++) {
            if (ObjectId(nodes[i]) == objectId) return (int)i;
        }
        if (Object *found = StaticObject(system, objectId)) {
            nodes.push_back(found);
            return (int)nodes.size() - 1;
        }
        return -1;
    };
    int at = nodeOf(DockedObjectId(ship));
    std::vector<std::pair<int, int>> left;
    for (auto &[planet, uid] : visits) left.push_back({nodeOf(ObjectId(planet)), uid});
    if (at < 0 || std::any_of(left.begin(), left.end(), [](auto &visit) { return visit.first < 0; }))
        return std::nullopt;
    plan::Paths paths = plan::FindPaths(system, nodes, [&](int node) { return node < holderCount; });
    std::vector<plan::Stop> stops;
    while (!left.empty()) {
        auto nearest = std::min_element(left.begin(), left.end(), [&](auto &a, auto &b) {
            int64_t da = paths.D(at, a.first), db = paths.D(at, b.first);
            return da != db ? da < db : a.first < b.first;
        });
        auto [target, uid] = *nearest;
        left.erase(std::find(left.begin(), left.end(), std::pair<int, int>{target, uid}));
        if (at != target && paths.D(at, target) >= plan::Unreachable) return std::nullopt;
        for (int node = at; node != target;) {
            node = paths.N(node, target);
            plan::Stop stop;
            stop.Node = node;
            stops.push_back(stop);
        }
        if (stops.empty() || stops.back().Node != target) {
            plan::Stop stop;
            stop.Node = target;
            stops.push_back(stop);
        }
        (park ? stops.back().Unload : stops.back().Load).push_back(uid);
        at = target;
    }
    plan::Result result;
    result.Nodes = nodes;
    plan::Route route;
    route.TransportId = ObjectId(ship);
    route.Stops = stops;
    result.Routes.push_back(route);
    return result;
}

Duty::Duty(Plan plan, ShipmentRun::Send send, ShipmentRun::Pause pause, ShipmentRun::Log log)
    : plan_(std::move(plan)), send_(std::move(send)), pause_(std::move(pause)), log_(std::move(log)) {}

void Duty::Step(Object *system, int64_t playerId, utc::Ticks now, utc::Time wallNow) {
    changed_ = false;
    if (done_) return;
    if (run_) run_->Step(system, now);
    if (run_ && !run_->Done()) return;
    run_.reset();
    Object *transport = objects::Ship(system, plan_.TransportId);
    std::vector<std::pair<Park, game::Ref>> parks;
    for (const Park &park : plan_.Parks) parks.push_back({park, StaticObject(system, park.PlanetId)});
    std::set<int> parked;
    for (auto &[park, planet] : parks) {
        if (!planet) continue;
        auto *jobs = TradeJobs(planet);
        if (!jobs) throw std::invalid_argument("a planet has no list of shipments");
        for (int i = 0; i < jobs->size; i++) {
            if (ShipmentUid(jobs->items->m_Items[i]) == park.ArtifactUid) parked.insert(park.ArtifactUid);
        }
    }
    std::set<int> aboard;
    if (transport) {
        for (Object *job : Carried(transport)) aboard.insert(ShipmentUid(job));
    }
    if (parked != wasParked_) {
        changed_ = true;
        for (auto &[park, planet] : parks) {
            if (parked.count(park.ArtifactUid) && !wasParked_.count(park.ArtifactUid)) {
                log_("brake: a level 1 artifact is parked on " + ShipmentRun::Describe(system, planet) + " until " +
                     utc::HourMinute(plan_.PickupAt) + "Z");
            }
        }
        wasParked_ = parked;
    }
    if (std::any_of(parks.begin(), parks.end(), [&](auto &entry) {
            return !parked.count(entry.first.ArtifactUid) && !aboard.count(entry.first.ArtifactUid);
        })) {
        Give("a level 1 artifact of the brake is neither aboard its transport nor on its planet");
        return;
    }
    if (!collecting_ && (wallNow >= plan_.PickupAt || (parked.size() < parks.size() && wallNow >= plan_.ParkBy))) {
        collecting_ = true;
        if (wallNow < plan_.PickupAt) {
            givenUp_ = "the level 1 artifacts were not all parked by " + utc::HourMinute(plan_.ParkBy) + "Z";
            log_("brake: " + *givenUp_ + "; loading the parked ones again");
        }
    }
    if (collecting_) {
        if (parked.empty()) {
            log_("brake: the level 1 artifacts are back aboard transport " + std::to_string(plan_.TransportId));
            if (givenUp_) {
                Give(*givenUp_);
                return;
            }
            done_ = true;
            return;
        }
        std::vector<std::pair<Park, game::Ref>> visits;
        for (auto &entry : parks) {
            if (parked.count(entry.first.ArtifactUid)) visits.push_back(entry);
        }
        run_ = Round(system, playerId, transport, visits, false, now);
        return;
    }
    if (parked.size() == parks.size()) return;
    std::vector<std::pair<Park, game::Ref>> visits;
    for (auto &entry : parks) {
        if (!parked.count(entry.first.ArtifactUid)) visits.push_back(entry);
    }
    run_ = Round(system, playerId, transport, visits, true, now);
}

std::unique_ptr<ShipmentRun> Duty::Round(Object *system, int64_t playerId, Object *transport,
                                         const std::vector<std::pair<Park, game::Ref>> &visits, bool park,
                                         utc::Ticks now) {
    std::optional<plan::Result> route;
    if (transport && std::none_of(visits.begin(), visits.end(), [](auto &entry) { return entry.second == nullptr; })) {
        std::vector<std::pair<game::Ref, int>> stops;
        for (auto &[entry, planet] : visits) stops.push_back({planet, entry.ArtifactUid});
        route = Route(system, playerId, transport, stops, park);
    }
    // A round that leaves an artifact where it was is tried again, a few times.
    if (!route || ++rounds_ > 2 * ((int)plan_.Parks.size() + 2)) {
        Give(!route ? "no route for transport " + std::to_string(plan_.TransportId) + " to the brake's planets"
                    : "the brake's rounds keep failing");
        return nullptr;
    }
    std::string planets;
    int firings = 0;
    for (auto &[entry, planet] : visits) {
        planets += (planets.empty() ? "" : ", ") + ShipmentRun::Describe(system, planet);
        firings += entry.Firings;
    }
    std::string plural = visits.size() == 1 ? "" : "s";
    log_(park ? "brake: taking " + std::to_string(visits.size()) + " level 1 artifact" + plural + " to " + planets +
                    " to skip " + std::to_string(firings) + " of their rolls"
              : "brake: loading the level 1 artifact" + plural + " again at " + planets);
    return std::make_unique<ShipmentRun>(*route, send_, pause_, log_, now);
}

void Duty::Give(const std::string &why) {
    log_("brake: " + why + "; giving the brake up");
    failed_ = why;
    done_ = true;
}

}  // namespace hades::pilot::artifact_brake
