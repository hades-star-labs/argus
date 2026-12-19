// The game's rules the plan keeps:
// - A transport loads only while docked at the shipment's holder, instantly in a home star
// (Globals.AllShipmentInstaLoadYS),
//   up to its hold (HasTransportCapacity); it delivers a shipment on reaching the shipment's destination, at any stop
//   of its route, by itself (OnReachedStaticObject, DeliverJobs).
// - A leg may not cross a hex no one has explored (PassesThroughEmptySector); such a trip goes by way of other holders,
//   the cheapest way round (Floyd's shortest paths over the legs that are allowed).
// - Every shipment in the run is loaded. Each is then delivered, or unloaded at a holder nearer its destination for a
//   later run (LogicUnloadJobFromFleetCommand, within the holder's room, GetFreeOutpostCapacity) when that costs less:
//   an unloaded shipment is charged the hydrogen of a later trip straight from there to its destination.
// - With Rush in a home star, a leg costs RushYSHydroDc percent less while the transport carries a shipment bound for
// the
//   leg's stop (LogicCapitalShip.IsRushActive, LogicSetStaticObjectWaypointCommand.GetFuelCostFP3FromCustomOrigin).
// - With DroneStaging (ShipmentDrone), the Shipment Drone's work in its reach is left to it, and with Stage a shipment
//   bound for the reach from outside is unloaded at a holder in the reach that is not its destination, for the drone to
//   deliver with its bonus, laid out as DroneStaging.Layout says (DroneGroups), keeping a slot free at every holder so
//   none fills. With the Regrouped layout the run also moves the reach's own shipments into their destination's groups.
//   Those moves come last under MaxShipments. Their credits come with the drone, not the run.
// - A transport carrying an artifact for the research station flies no shipments (CarriesArtifact). Docked at the
//   research station, it hands the artifact over by itself once a slot there is free
//   (LogicCapitalShip.DeliverArtifacts), which happens when finished research is collected (ResearchDuty), so it waits
//   there. The strategic artifact goes to no research station; aboard for good, it only takes room. Cargo a run cannot
//   move takes room from a transport's hold.
//
// The search finds one transport's cheapest run by A* over where it is and how many of each group of interchangeable
// shipments are waiting, aboard or done (Search): its estimate of what is left never overstates the cost, so the result
// is exact. One transport takes every waiting shipment, whichever of the two does it for less. A run takes at most
// MaxShipments; past that, the ones cheapest to deliver on their own go first and the rest wait for a later run. The
// caller's deadline stops a search that runs too long, the caller's flag one it no longer wants, and MemoryLimit one
// whose table and queue grow too big for the container (Canceled).
#include "shipment_plan.hpp"

#include "dotnet_collections.hpp"
#include "game_names.hpp"
#include "rules.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <numeric>
#include <tuple>

namespace hades::pilot::shipment_drone {

bool IsWork(game::Object *holder, game::Object *job, const std::set<int> &reach) {
    using namespace objects;
    int destination = Destination(job);
    return Artifact(job) == nullptr && ResourceType(job) == 0 && reach.count(ObjectId(holder)) > 0 &&
           reach.count(destination) > 0 && destination != ObjectId(holder);
}

}  // namespace hades::pilot::shipment_drone

namespace hades::pilot::shipment_plan {

namespace {

using namespace objects;
using game::Object;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName RushYSSpeedIncr{LogicModuleData, "RushYSSpeedIncr"};
const game::FieldName RushYSHydroDc{LogicModuleData, "RushYSHydroDc"};

game::Refs Ships(Object *system) { return SortedValues(SortedShips.Read<Object *>(system)); }

game::Refs Jobs(Object *holder) {
    auto *jobs = TradeJobs(holder);
    if (!jobs) throw std::invalid_argument("a holder has no list of shipments");
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

game::Refs Carried(Object *ship) {
    auto *jobs = CarriedJobs(ship);
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

game::Refs Holders(Object *system, int64_t playerId) {
    game::Refs holders;
    for (Object *item : StaticObjects(system)) {
        if (Owner(item) == playerId && SupportsShipments(item) && !IsAsteroidField(item)) holders.push_back(item);
    }
    return holders;
}

bool Movable(Object *system, int64_t playerId, Object *job) {
    int64_t restrict = RestrictPickup(job);
    return Artifact(job) == nullptr && !IsRelic(job) && (restrict == 0 || restrict == playerId) &&
           StaticObject(system, Destination(job)) != nullptr;
}

std::mutex reservedLock;
std::set<int> reservedShips;

void CheckCancel(const std::atomic<int> *cancel) {
    // The search runs long with no call into the game: on NativeAOT, a point where a collection may stop it.
    ::hades::game::SafePoint();
    if (cancel && cancel->load() != 0) throw Canceled("The operation was canceled.");
}

// Where shipments for the drone go in its reach, by object id. Every holder keeps one slot free: a planet's firing adds
// one shipment to the planet and to each of its moons, and a holder over its limit then drops its oldest ordinary
// shipment (LogicShipmentGenerationComponent.GenerateShipments).
// - Spread: each staged shipment at the holder with the most room.
// - Grouped: each staged shipment joins its destination's unfinished group (fewer than the drone's hold at one
//   holder), else starts a group at the holder with the most room.
// - Regrouped: as Grouped, and the reach's own shipments are moved into their destination's groups as well, when
//   that saves the drone a trip.
class DroneGroups {
public:
    DroneGroups(Object *system, const DroneStaging &drone, const game::Refs &reach) : system_(system), drone_(drone) {
        for (Object *item : reach) {
            int id = ObjectId(item);
            if (room_.count(id)) throw std::invalid_argument("a holder is in the drone's reach twice");
            order_.push_back(id);
            room_[id] = FreeOutpostCapacity(item) - 1;
        }
        for (Object *holder : reach) {
            for (Object *job : Jobs(holder)) {
                if (!shipment_drone::IsWork(holder, job, drone.Reach)) continue;
                count_[{ObjectId(holder), Destination(job)}] =
                    Count(ObjectId(holder), Destination(job)) + SlotsUsed(job);
            }
        }
    }

    // The holder to stage a shipment bound for `destination` at, its room taken; -1 when none has room.
    int Stage(int destination, int slots) {
        std::vector<int> open;
        for (int holder : order_) {
            if (holder != destination && room_[holder] >= slots) open.push_back(holder);
        }
        std::vector<int> byRoom = open;
        std::stable_sort(byRoom.begin(), byRoom.end(), [&](int a, int b) {
            return std::make_tuple(-room_[a], Distance(a, destination), a) <
                   std::make_tuple(-room_[b], Distance(b, destination), b);
        });
        std::vector<int> choices;
        if (drone_.Layout != DroneLayout::Spread) {
            for (int holder : open) {
                int part = Count(holder, destination) % drone_.Hold;
                if (part != 0 && part + slots <= drone_.Hold) choices.push_back(holder);
            }
            std::stable_sort(choices.begin(), choices.end(), [&](int a, int b) {
                int partA = Count(a, destination) % drone_.Hold, partB = Count(b, destination) % drone_.Hold;
                return partA != partB ? partA > partB : a < b;
            });
        }
        choices.insert(choices.end(), byRoom.begin(), byRoom.end());
        int chosen = choices.empty() ? -1 : choices[0];
        if (chosen >= 0) Take(chosen, destination, slots);
        return chosen;
    }

    // The reach's own shipments to move into their destination's groups, each with the holder it goes to: a holder's
    // whole lot for a destination joins another holder's lot for it when that saves the drone a trip and the other
    // has room, the smallest lots first, into the biggest. The room a move frees is not counted until the run.
    std::vector<std::pair<game::Ref, int>> Regroup(const game::Refs &reach,
                                                   const std::function<bool(Object *)> &movable) {
        std::vector<std::pair<game::Ref, int>> moves;
        if (drone_.Layout != DroneLayout::Regrouped) return moves;
        for (int destination : drone_.Reach) {
            bool merged = true;
            while (merged) {
                merged = false;
                game::Refs lots;
                for (Object *holder : reach) {
                    if (ObjectId(holder) != destination && Count(ObjectId(holder), destination) > 0)
                        lots.push_back(holder);
                }
                std::stable_sort(lots.begin(), lots.end(), [&](Object *a, Object *b) {
                    int countA = Count(ObjectId(a), destination), countB = Count(ObjectId(b), destination);
                    return countA != countB ? countA < countB : ObjectId(a) < ObjectId(b);
                });
                for (Object *from : lots) {
                    int fromId = ObjectId(from);
                    game::Refs lot;
                    for (Object *job : Jobs(from)) {
                        if (Destination(job) == destination && shipment_drone::IsWork(from, job, drone_.Reach) &&
                            movable(job) &&
                            std::none_of(moves.begin(), moves.end(), [&](auto &move) { return move.first == job; })) {
                            lot.push_back(job);
                        }
                    }
                    int slots = 0;
                    for (Object *job : lot) slots += SlotsUsed(job);
                    if (slots == 0 || slots != Count(fromId, destination)) continue;
                    std::vector<int> targets;
                    for (Object *holder : lots) {
                        int id = ObjectId(holder);
                        if (id != fromId && room_[id] >= slots &&
                            Trips(Count(id, destination) + slots) < Trips(Count(id, destination)) + Trips(slots)) {
                            targets.push_back(id);
                        }
                    }
                    std::stable_sort(targets.begin(), targets.end(), [&](int a, int b) {
                        int countA = Count(a, destination), countB = Count(b, destination);
                        return countA != countB ? countA > countB : a < b;
                    });
                    int to = targets.empty() ? -1 : targets[0];
                    if (to < 0 || (int)(moves.size() + lot.size()) > drone_.MaxMoves) continue;
                    for (Object *job : lot) moves.push_back({job, to});
                    count_[{fromId, destination}] = 0;
                    Take(to, destination, slots);
                    merged = true;
                    break;
                }
            }
        }
        return moves;
    }

private:
    int Count(int holder, int destination) const {
        auto found = count_.find({holder, destination});
        return found == count_.end() ? 0 : found->second;
    }
    int Trips(int count) const { return (int)(((int64_t)count + drone_.Hold - 1) / drone_.Hold); }
    int Distance(int from, int to) const {
        return objects::Distance(DockPosition(StaticObject(system_, from)), DockPosition(StaticObject(system_, to)));
    }
    void Take(int holder, int destination, int slots) {
        room_[holder] -= slots;
        count_[{holder, destination}] = Count(holder, destination) + slots;
    }

    game::Ref system_;
    const DroneStaging &drone_;
    std::vector<int> order_;
    std::map<int, int> room_;
    std::map<std::pair<int, int>, int> count_;
};

struct Transport {
    game::Ref Ship;
    int Start, Capacity, Rate, Rush;
};

// The shipments a capped run takes, one at a time by what each adds to the holders the run already calls at (where
// the transports are docked and where shipments aboard go): reaching its holder from the nearest of them, then its
// destination from there or from the nearest of them, nothing for a holder already called at. Ties go to the larger
// reward. Moves into the drone's groups come after every shipment going somewhere.
std::vector<Shipment> PickForRun(const std::vector<Shipment> &waiting, int keep, const std::vector<int> &calledAt,
                                 const Paths &paths, const std::set<int> &regrouped) {
    std::set<int> calls(calledAt.begin(), calledAt.end());
    auto from = [&](int node) {
        if (calls.count(node)) return (int64_t)0;
        if (calls.empty()) throw std::logic_error("Sequence contains no elements");
        int64_t least = std::numeric_limits<int64_t>::max();
        for (int call : calls) least = std::min(least, paths.D(call, node));
        return least;
    };
    auto adds = [&](const Shipment &shipment) {
        return from(shipment.Origin) +
               (calls.count(shipment.Destination)
                    ? 0
                    : std::min(paths.D(shipment.Origin, shipment.Destination), from(shipment.Destination)));
    };
    std::vector<Shipment> picked;
    for (bool moves : {false, true}) {
        std::vector<Shipment> left;
        for (const Shipment &shipment : waiting) {
            if ((regrouped.count(shipment.Uid) > 0) == moves) left.push_back(shipment);
        }
        while ((int)picked.size() < keep && !left.empty()) {
            size_t best = 0;
            int64_t bestAdds = adds(left[0]);
            for (size_t i = 1; i < left.size(); i++) {
                int64_t value = adds(left[i]);
                if (value < bestAdds ||
                    (value == bestAdds && (left[i].Reward > left[best].Reward ||
                                           (left[i].Reward == left[best].Reward && left[i].Uid < left[best].Uid)))) {
                    best = i;
                    bestAdds = value;
                }
            }
            Shipment next = left[best];
            left.erase(left.begin() + best);
            picked.push_back(next);
            calls.insert(next.Origin);
            calls.insert(next.Destination);
        }
    }
    return picked;
}

// A binary min-heap of 64-bit values, growing by half again when full.
class MinHeap {
public:
    int64_t Bytes() const { return (int64_t)items_.size() * 8; }

    void Push(uint64_t item) {
        if (count_ == items_.size()) items_.resize(items_.size() + items_.size() / 2);
        size_t i = count_++;
        while (i > 0) {
            size_t parent = (i - 1) >> 1;
            if (items_[parent] <= item) break;
            items_[i] = items_[parent];
            i = parent;
        }
        items_[i] = item;
    }

    bool TryPop(uint64_t &item) {
        if (count_ == 0) return false;
        item = items_[0];
        uint64_t last = items_[--count_];
        size_t i = 0;
        while (true) {
            size_t child = 2 * i + 1;
            if (child >= count_) break;
            if (child + 1 < count_ && items_[child + 1] < items_[child]) child++;
            if (items_[child] >= last) break;
            items_[i] = items_[child];
            i = child;
        }
        items_[i] = last;
        return true;
    }

private:
    std::vector<uint64_t> items_ = std::vector<uint64_t>(1024);
    size_t count_ = 0;
};

// Each state reached with its cost and the state it was reached from: open addressing over a power of two of slots,
// filled to three quarters.
class StateTable {
public:
    static constexpr uint64_t Empty = ~0ULL;
    static constexpr int SlotBytes = 24;

    struct Entry {
        int64_t Cost;
        uint64_t From;
    };

    explicit StateTable(size_t slots) { Resize(slots); }

    size_t Count() const { return count_; }
    size_t Capacity() const { return keys_.size() / 4 * 3; }
    size_t Slots() const { return keys_.size(); }
    int64_t Bytes() const { return (int64_t)keys_.size() * SlotBytes; }

    Entry *Find(uint64_t key) {
        size_t slot = Locate(key);
        return keys_[slot] == key ? &entries_[slot] : nullptr;
    }

    // The entry for key, added (with known false) when missing.
    Entry &GetOrAdd(uint64_t key, bool &known) {
        size_t slot = Locate(key);
        known = keys_[slot] == key;
        if (!known) {
            keys_[slot] = key;
            entries_[slot] = {0, 0};
            count_++;
        }
        return entries_[slot];
    }

    void Resize(size_t slots) {
        std::vector<uint64_t> keys(slots, Empty);
        std::vector<Entry> entries(slots);
        keys.swap(keys_);
        entries.swap(entries_);
        for (size_t i = 0; i < keys.size(); i++) {
            if (keys[i] == Empty) continue;
            size_t slot = Locate(keys[i]);
            keys_[slot] = keys[i];
            entries_[slot] = entries[i];
        }
    }

private:
    size_t Locate(uint64_t key) const {
        size_t mask = keys_.size() - 1;
        uint64_t hash = key * 0x9E3779B97F4A7C15ULL;
        size_t slot = (size_t)(hash >> 20) & mask;
        while (keys_[slot] != Empty && keys_[slot] != key) slot = (slot + 1) & mask;
        return slot;
    }

    std::vector<uint64_t> keys_;
    std::vector<Entry> entries_;
    size_t count_ = 0;
};

int LeadingZeros(uint32_t value) { return value == 0 ? 32 : __builtin_clz(value); }

// One transport's cheapest run, by A*. Shipments that differ in nothing the run's cost depends on (origin, destination,
// slots, where they started this run, whether only their destination takes them, and whether they start aboard) form a
// group, and a state holds for each group how many are waiting and how many aboard, the rest done, with the node above
// them: which of a group's shipments goes first changes no cost, so this finds the same cheapest run as tracking each
// shipment, over fewer states. Arriving at a node delivers what is aboard for it, at every holder passed on the way;
// there the transport may unload shipments not for it where that brings them nearer their destination than where they
// started this run and the holder has room (each charged a later direct trip), then load any of the shipments waiting
// there that fit. The cost is the hydrogen flown plus that of later trips.
//
// Memory (MemoryLimit): one table holds each state reached with its cost and the state it was reached from, the cost's
// sign bit marking it expanded; the route works each step out again from its two states. The table doubles while far
// from the budget, then grows once to the most that fits beside its old arrays and the queue. The queue holds each
// entry's estimate and state packed in one 64-bit value, estimate first, so ties go to the lower state.
class Search {
public:
    struct Outcome {
        int64_t Cost = 0, Later = 0;
        std::optional<Route> Route;
    };

    Search(const std::vector<Shipment> &all, const Paths &paths, const std::vector<int> &freeRoom,
           std::chrono::system_clock::time_point giveUpAt, const std::atomic<int> *cancel)
        : all_(all), paths_(paths), freeRoom_(freeRoom), giveUpAt_(giveUpAt), cancel_(cancel) {}

    Outcome Best(const Transport &transport, int mask) {
        std::pair<int, int> key{ObjectId(transport.Ship), mask};
        auto found = memo_.find(key);
        if (found != memo_.end()) return found->second;
        Outcome outcome = Run(transport, mask);
        memo_[key] = outcome;
        return outcome;
    }

private:
    struct Group {
        int Origin, Destination, Slots, StartedAt;
        bool OnlyAtDestination, Aboard;
        std::vector<int> Uids, Rewards;
        int WaitingShift = 0, AboardShift = 0;
        uint64_t Field = 0;
    };

    // Steps a counter whose digits run from 0 to most; false once it has gone through them all.
    static bool Advance(std::vector<int> &counter, const std::vector<int> &most) {
        for (size_t k = 0; k < counter.size(); k++) {
            if (counter[k] < most[k]) {
                counter[k]++;
                return true;
            }
            counter[k] = 0;
        }
        return false;
    }

    Outcome Run(const Transport &transport, int mask) {
        std::vector<int> mine;
        for (int i = 0; i < (int)all_.size(); i++) {
            if (mask & (1 << i)) mine.push_back(i);
        }
        Route route;
        route.TransportId = ObjectId(transport.Ship);
        if (mine.empty()) return {0, 0, route};
        const int64_t unit = FuelFPUnit();
        auto fuel = [&](int64_t length) { return length * transport.Rate * unit / 5000; };

        // The groups, in the order their first shipment comes.
        std::vector<Group> groups;
        for (int i : mine) {
            const Shipment &s = all_[i];
            int startedAt = s.Origin >= 0 ? s.Origin : transport.Start;
            bool aboard = s.CarriedBy >= 0;
            auto same = std::find_if(groups.begin(), groups.end(), [&](const Group &g) {
                return g.Origin == s.Origin && g.Destination == s.Destination && g.Slots == s.Slots &&
                       g.StartedAt == startedAt && g.OnlyAtDestination == s.OnlyAtDestination && g.Aboard == aboard;
            });
            if (same == groups.end()) {
                groups.push_back(
                    Group{s.Origin, s.Destination, s.Slots, startedAt, s.OnlyAtDestination, aboard, {}, {}});
                same = groups.end() - 1;
            }
            same->Uids.push_back(s.Uid);
            same->Rewards.push_back(s.Reward);
        }
        int nodeShift = 0;
        for (Group &group : groups) {
            int bits = 32 - LeadingZeros((uint32_t)group.Uids.size());
            group.Field = (1ULL << bits) - 1;
            if (!group.Aboard) {
                group.WaitingShift = nodeShift;
                nodeShift += bits;
            }
            group.AboardShift = nodeShift;
            nodeShift += bits;
        }
        int stateBits = nodeShift + 32 - LeadingZeros((uint32_t)std::max(1, paths_.Count - 1));
        // 25 bits of estimate hold 33,000 hydrogen, more than any storage; MaxShipments and a star's holders stay
        // within this.
        if (stateBits > 39) {
            throw std::logic_error("a state of " + std::to_string(stateBits) +
                                   " bits leaves too few for the queue's estimate");
        }
        const uint64_t codeMask = (1ULL << nodeShift) - 1;
        const uint64_t stateMask = (1ULL << stateBits) - 1;
        // An estimate past this (tens of thousands of hydrogen, so a route that cannot be flown) sorts as this.
        const int64_t estimateCap = (1LL << (64 - stateBits)) - 1;
        auto waitingOf = [&](uint64_t code, const Group &g) {
            return g.Aboard ? 0 : (int)((code >> g.WaitingShift) & g.Field);
        };
        auto aboardOf = [&](uint64_t code, const Group &g) { return (int)((code >> g.AboardShift) & g.Field); };
        auto withWaiting = [&](uint64_t code, const Group &g, int count) {
            return (code & ~(g.Field << g.WaitingShift)) | (uint64_t)count << g.WaitingShift;
        };
        auto withAboard = [&](uint64_t code, const Group &g, int count) {
            return (code & ~(g.Field << g.AboardShift)) | (uint64_t)count << g.AboardShift;
        };
        uint64_t start = 0;
        for (const Group &group : groups) {
            start = group.Aboard ? withAboard(start, group, (int)group.Uids.size())
                                 : withWaiting(start, group, (int)group.Uids.size());
        }
        const uint64_t goal = 0;
        const Paths &p = paths_;

        // Never more than is owed, so the result is exact: the longest single errand left, or, for two groups still
        // waiting, both their holders visited in the better order and the second's shipment taken on to its
        // destination (unloaded nearer, it still pays at least that, flown or as a later trip). Where an aboard
        // shipment ends is left out of the pairs, since one unloaded on the way never goes to its destination.
        auto estimate = [&](int node, uint64_t code) -> int64_t {
            int64_t most = 0;
            for (size_t x = 0; x < groups.size(); x++) {
                const Group &group = groups[x];
                if (aboardOf(code, group) > 0) most = std::max(most, p.D(node, group.Destination));
                if (waitingOf(code, group) == 0) continue;
                most = std::max(most, p.D(node, group.Origin) + p.D(group.Origin, group.Destination));
                for (size_t y = x + 1; y < groups.size(); y++) {
                    const Group &other = groups[y];
                    if (waitingOf(code, other) > 0) {
                        int64_t both = std::min(p.D(node, group.Origin) + p.D(group.Origin, other.Origin) +
                                                    p.D(other.Origin, other.Destination),
                                                p.D(node, other.Origin) + p.D(other.Origin, group.Origin) +
                                                    p.D(group.Origin, group.Destination));
                        most = std::max(most, both);
                    }
                }
            }
            return most >= Unreachable ? estimateCap : fuel(most) * (100 - transport.Rush) / 100;
        };

        // Flying from at to target delivers, at every holder passed, what is aboard for it; Rush lowers each leg to a
        // holder that a shipment aboard is bound for.
        auto fly = [&](int at, int target, uint64_t code) -> std::pair<uint64_t, int64_t> {
            int64_t flown = 0;
            for (int from = at, node = p.N(at, target);; from = node, node = p.N(node, target)) {
                bool rushed = false;
                for (const Group &group : groups) {
                    if (group.Destination == node && aboardOf(code, group) > 0) {
                        code = withAboard(code, group, 0);
                        rushed = true;
                    }
                }
                int64_t leg = fuel(p.D(from, node));
                flown += rushed ? leg * (100 - transport.Rush) / 100 : leg;
                if (node == target) return {code, flown};
            }
        };

        // The nodes worth flying to: a destination of a shipment aboard, the origin of one waiting, or a holder an
        // aboard shipment could be unloaded at.
        auto targets = [&](int at, uint64_t code) {
            dotnet::IntSet found;
            for (const Group &group : groups) {
                if (aboardOf(code, group) > 0) {
                    found.Add(group.Destination);
                    for (int node = 0; node < (int)freeRoom_.size() && !group.OnlyAtDestination; node++) {
                        if (freeRoom_[node] > 0 &&
                            p.D(node, group.Destination) < p.D(group.StartedAt, group.Destination)) {
                            found.Add(node);
                        }
                    }
                }
                if (waitingOf(code, group) > 0) found.Add(group.Origin);
            }
            found.Remove(at);
            return found.Values();
        };

        // What may be done at a node: unload any number of a group's shipments aboard that are not for it, where it is
        // nearer their destination than where they started this run and the holder has room, then load any number of
        // a group's shipments waiting here that fit the hold. Gives each new code with the later trips' cost.
        auto choices = [&](int node, uint64_t arrived) {
            std::vector<std::pair<uint64_t, int64_t>> out;
            std::vector<const Group *> unloadable, loadable;
            int used = 0;
            for (const Group &group : groups) {
                int aboard = aboardOf(arrived, group);
                used += aboard * group.Slots;
                if (aboard > 0 && group.Destination != node && !group.OnlyAtDestination && freeRoom_[node] > 0 &&
                    p.D(node, group.Destination) < p.D(group.StartedAt, group.Destination)) {
                    unloadable.push_back(&group);
                } else if (waitingOf(arrived, group) > 0 && group.Origin == node) {
                    loadable.push_back(&group);
                }
            }
            std::vector<int> unloadMost, loadMost;
            for (const Group *group : unloadable) unloadMost.push_back(aboardOf(arrived, *group));
            for (const Group *group : loadable) loadMost.push_back(waitingOf(arrived, *group));
            std::vector<int> unload(unloadable.size());
            do {
                int unloadSlots = 0;
                int64_t later = 0;
                uint64_t afterUnload = arrived;
                for (size_t k = 0; k < unloadable.size(); k++) {
                    const Group &group = *unloadable[k];
                    unloadSlots += unload[k] * group.Slots;
                    later += unload[k] * fuel(p.D(node, group.Destination));
                    afterUnload = withAboard(afterUnload, group, unloadMost[k] - unload[k]);
                }
                if (unloadSlots > freeRoom_[node]) continue;
                int room = transport.Capacity - used + unloadSlots;
                std::vector<int> load(loadable.size());
                do {
                    int loadSlots = 0;
                    uint64_t after = afterUnload;
                    for (size_t k = 0; k < loadable.size(); k++) {
                        const Group &group = *loadable[k];
                        loadSlots += load[k] * group.Slots;
                        after = withWaiting(withAboard(after, group, aboardOf(afterUnload, group) + load[k]), group,
                                            loadMost[k] - load[k]);
                    }
                    if (loadSlots <= room) out.push_back({after, later});
                } while (Advance(load, loadMost));
            } while (Advance(unload, unloadMost));
            return out;
        };

        constexpr int TableBytesPerState = StateTable::SlotBytes * 4 / 3;
        constexpr int QueueBytesPerState = 12;
        StateTable table(8192);
        MinHeap queue;
        constexpr uint64_t NoState = ~0ULL;
        int expanded = 0;
        auto outOfMemory = [&] {
            return Canceled("reached the memory limit of " + std::to_string(MemoryLimit >> 30) + " GB with " +
                            std::to_string(expanded) + " states expanded of " + std::to_string(table.Count()) +
                            " reached");
        };
        auto grow = [&] {
            int64_t capacity = (int64_t)table.Capacity();
            int64_t free = MemoryLimit - queue.Bytes() - table.Bytes();
            int64_t most =
                std::min(free * 95 / 100 / TableBytesPerState, MemoryLimit / (TableBytesPerState + QueueBytesPerState));
            int64_t target = most >= 4 * capacity ? 2 * capacity : most;
            size_t slots = table.Slots();
            while ((int64_t)((slots * 2) / 4 * 3) <= target) slots *= 2;
            if (target <= capacity + capacity / 20 || slots == table.Slots()) throw outOfMemory();
            table.Resize(slots);
        };
        auto offer = [&](uint64_t state, int64_t total, uint64_t from) {
            if (table.Count() >= table.Capacity() && !table.Find(state)) grow();
            bool known = false;
            StateTable::Entry &entry = table.GetOrAdd(state, known);
            if (known && (entry.Cost < 0 || entry.Cost <= total)) return;
            entry = {total, from};
            int64_t guess = std::min(total + estimate((int)(state >> nodeShift), state & codeMask), estimateCap);
            queue.Push((uint64_t)guess << stateBits | state);
        };

        for (auto &[code, later] : choices(transport.Start, start)) {
            offer((uint64_t)transport.Start << nodeShift | code, later, NoState);
        }
        uint64_t reached = NoState;
        int popped = 0;
        uint64_t packed = 0;
        while (queue.TryPop(packed)) {
            if (++popped % 4096 == 0) {
                CheckCancel(cancel_);
                if (std::chrono::system_clock::now() > giveUpAt_) throw Canceled("ran out of time");
                if (queue.Bytes() + table.Bytes() > MemoryLimit) throw outOfMemory();
            }
            uint64_t state = packed & stateMask;
            StateTable::Entry *entry = table.Find(state);
            if (entry->Cost < 0) continue;
            int64_t here = entry->Cost;
            entry->Cost = here | std::numeric_limits<int64_t>::min();
            expanded++;
            int at = (int)(state >> nodeShift);
            uint64_t code = state & codeMask;
            if (code == goal) {
                reached = state;
                break;
            }
            for (int target : targets(at, code)) {
                if (p.D(at, target) >= Unreachable) continue;
                auto [arrived, flown] = fly(at, target, code);
                for (auto &[after, later] : choices(target, arrived)) {
                    offer((uint64_t)target << nodeShift | after, here + flown + later, state);
                }
            }
        }
        if (reached == NoState) return {Unreachable, 0, std::nullopt};

        // The route from the start, each stop with what is unloaded and loaded there, and the later trips' share: each
        // step worked out again from its two states. Within a group the steps move anonymous tokens; those unloaded
        // nearer their destination then take the group's lowest rewards, so the run delivers the most credits the
        // route allows.
        std::vector<uint64_t> path;
        for (uint64_t state = reached; state != NoState; state = table.Find(state)->From) path.push_back(state);
        std::reverse(path.begin(), path.end());
        int tokens = 0;
        std::vector<int> tokenGroup(mine.size());
        std::vector<bool> tokenUnloaded(mine.size());
        std::vector<std::deque<int>> aboardTokens(groups.size());
        for (size_t x = 0; x < groups.size(); x++) {
            for (size_t k = 0; groups[x].Aboard && k < groups[x].Uids.size(); k++) {
                tokenGroup[tokens] = (int)x;
                aboardTokens[x].push_back(tokens++);
            }
        }
        struct Move {
            int Node;
            std::vector<int> Unload, Load;
        };
        std::vector<Move> moves;
        int64_t laterTotal = 0;
        int previousNode = transport.Start;
        uint64_t previous = start;
        for (size_t step = 0; step < path.size(); step++) {
            int node = (int)(path[step] >> nodeShift);
            uint64_t code = path[step] & codeMask;
            uint64_t arrived = step == 0 ? start : fly(previousNode, node, previous).first;
            std::vector<int> unloadTokens, loadTokens;
            for (size_t x = 0; x < groups.size(); x++) {
                const Group &group = groups[x];
                if (aboardOf(arrived, group) == 0) aboardTokens[x].clear();
                int loaded = waitingOf(arrived, group) - waitingOf(code, group);
                int unloaded = aboardOf(arrived, group) + loaded - aboardOf(code, group);
                for (int k = 0; k < unloaded; k++) {
                    if (aboardTokens[x].empty()) throw std::logic_error("Queue empty.");
                    int token = aboardTokens[x].front();
                    aboardTokens[x].pop_front();
                    tokenUnloaded[token] = true;
                    unloadTokens.push_back(token);
                    laterTotal += fuel(p.D(node, group.Destination));
                }
                for (int k = 0; k < loaded; k++) {
                    tokenGroup[tokens] = (int)x;
                    loadTokens.push_back(tokens);
                    aboardTokens[x].push_back(tokens++);
                }
            }
            moves.push_back({node, unloadTokens, loadTokens});
            previousNode = node;
            previous = code;
        }
        std::vector<int> tokenUid(tokens);
        for (size_t x = 0; x < groups.size(); x++) {
            const Group &group = groups[x];
            std::vector<int> order(group.Uids.size());
            std::iota(order.begin(), order.end(), 0);
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                return group.Rewards[a] != group.Rewards[b] ? group.Rewards[a] < group.Rewards[b]
                                                            : group.Uids[a] < group.Uids[b];
            });
            std::vector<int> groupTokens;
            for (int token = 0; token < tokens; token++) {
                if (tokenGroup[token] == (int)x) groupTokens.push_back(token);
            }
            std::stable_sort(groupTokens.begin(), groupTokens.end(), [&](int a, int b) {
                return tokenUnloaded[a] != tokenUnloaded[b] ? (bool)tokenUnloaded[a] : a < b;
            });
            for (size_t k = 0; k < groupTokens.size(); k++) tokenUid[groupTokens[k]] = group.Uids[order[k]];
        }
        // The legs between stops become stops too, at the holders passed, so the route can be flown leg by leg.
        int at0 = transport.Start;
        for (const Move &move : moves) {
            Stop stop;
            stop.Node = move.Node;
            for (int token : move.Unload) stop.Unload.push_back(tokenUid[token]);
            for (int token : move.Load) stop.Load.push_back(tokenUid[token]);
            for (int node = at0 == stop.Node ? stop.Node : p.N(at0, stop.Node); node != stop.Node;
                 node = p.N(node, stop.Node)) {
                Stop passed;
                passed.Node = node;
                route.Stops.push_back(passed);
            }
            if (stop.Node != at0 || !stop.Load.empty() || !stop.Unload.empty()) route.Stops.push_back(stop);
            at0 = stop.Node;
        }
        int64_t cost = table.Find(reached)->Cost & std::numeric_limits<int64_t>::max();
        route.FuelFP3 = cost - laterTotal;
        return {cost, laterTotal, route};
    }

    const std::vector<Shipment> &all_;
    const Paths &paths_;
    const std::vector<int> &freeRoom_;
    std::chrono::system_clock::time_point giveUpAt_;
    const std::atomic<int> *cancel_;
    std::map<std::pair<int, int>, Outcome> memo_;
};

}  // namespace

namespace reserved {
void Add(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    reservedShips.insert(shipId);
}
void Remove(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    reservedShips.erase(shipId);
}
bool Contains(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    return reservedShips.count(shipId) > 0;
}
int Count() {
    ::hades::game::LockGuard hold(reservedLock);
    return (int)reservedShips.size();
}
std::vector<int> All() {
    ::hades::game::LockGuard hold(reservedLock);
    return std::vector<int>(reservedShips.begin(), reservedShips.end());
}
}  // namespace reserved

int RushDiscount(Object *system, Object *ship) {
    Object *rush = nullptr;
    for (Object *module : SlotModules(ship)) {
        if (module && RushYSSpeedIncr.Read<int>(ModuleData(module)) > 0) {
            rush = module;
            break;
        }
    }
    if (!IsYellowStar(system) || !rush) return 0;
    auto *discounts = RushYSHydroDc.Read<game::List<int> *>(ModuleData(rush));
    int level = ModuleLevel(rush);
    if (!discounts) throw std::invalid_argument("a Rush module has no hydrogen discounts");
    if (level < 0 || level >= discounts->size)
        throw std::out_of_range("a Rush module's level has no hydrogen discount");
    return discounts->items->m_Items[level];
}

// A leg's distance is the one flown on the route the game's client gives it (lane_route::AcceleratedPath): through the
// active warp lanes when they make it shorter, the jump between linked hubs free, and straight otherwise. A straight
// leg may not cross a hex no one has explored, so such a trip goes by way of other nodes, only those through allows.
Paths FindPaths(Object *system, const game::Refs &nodes, const std::function<bool(int)> &through) {
    int n = (int)nodes.size();
    Paths paths;
    paths.Count = n;
    paths.Distance.assign((size_t)n * n, 0);
    paths.Next.assign((size_t)n * n, 0);
    std::vector<Vector2> docks;
    for (Object *item : nodes) docks.push_back(DockPosition(item));
    auto at = [n](int a, int b) { return (size_t)a * n + b; };
    for (int a = 0; a < n; a++) {
        for (int b = 0; b < n; b++) {
            std::optional<game::Refs> lanes;
            if (a != b) lanes = lane_route::AcceleratedPath(system, nodes[a], nodes[b]);
            bool allowed = a == b || lanes || !PassesThroughEmptySector(system, docks[a], docks[b]);
            paths.Distance[at(a, b)] = a == b     ? 0
                                       : !allowed ? Unreachable
                                       : lanes    ? lane_route::Distance(docks[a], *lanes)
                                                  : Distance(docks[a], docks[b]);
            paths.Next[at(a, b)] = allowed ? b : -1;
        }
    }
    for (int k = 0; k < n; k++) {
        if (!through(k)) continue;
        for (int a = 0; a < n; a++) {
            for (int b = 0; b < n; b++) {
                if (paths.Distance[at(a, k)] + paths.Distance[at(k, b)] < paths.Distance[at(a, b)]) {
                    paths.Distance[at(a, b)] = paths.Distance[at(a, k)] + paths.Distance[at(k, b)];
                    paths.Next[at(a, b)] = paths.Next[at(a, k)];
                }
            }
        }
    }
    return paths;
}

bool CarriesArtifact(Object *ship) {
    for (Object *job : Carried(ship)) {
        if (IsArtifactButNotRelic(job) && !strategic_artifact::Is(job)) return true;
    }
    return false;
}

std::pair<std::optional<std::string>, std::optional<std::string>> Readiness(Object *system, int64_t playerId,
                                                                            const DroneStaging *drone) {
    game::Refs holders = Holders(system, playerId);
    int waiting = 0;
    for (Object *holder : holders) {
        for (Object *job : Jobs(holder)) {
            if (Movable(system, playerId, job) && !(drone && shipment_drone::IsWork(holder, job, drone->Reach))) {
                waiting += SlotsUsed(job);
            }
        }
    }
    int hold = 0;
    int withArtifacts = 0;
    for (Object *ship : Ships(system)) {
        if (Owner(ship) != playerId || IsDrone(ship) || ForWhiteStarOnly(system, ship)) continue;
        int total = TradeCapacity(ship).second;
        if (total > 0 && CarriesArtifact(ship)) {
            withArtifacts++;
            continue;
        }
        int strategic = 0;
        for (Object *job : Carried(ship)) {
            if (strategic_artifact::Is(job)) strategic += SlotsUsed(job);
        }
        hold = std::max(hold, total - strategic);
    }
    if (hold == 0 && withArtifacts > 0) {
        return {std::nullopt,
                "every transport carries an artifact for the research station (" + std::to_string(withArtifacts) + ")"};
    }
    int full = 0;
    for (Object *holder : holders) {
        if (objects::MaxShipments(holder) > 0 && ShipmentSlotsUsed(holder) >= objects::MaxShipments(holder)) full++;
    }
    if (full > 0) return {std::to_string(full) + " holder" + (full == 1 ? " is" : "s are") + " full", std::nullopt};
    if (hold > 0 && waiting >= hold) {
        return {std::to_string(waiting) + " slots of shipments wait, a full hold of " + std::to_string(hold),
                std::nullopt};
    }
    return {std::nullopt, std::to_string(waiting) + " slot" + (waiting == 1 ? "" : "s") +
                              " of shipments wait, under a hold of " + std::to_string(hold) +
                              ", and no holder is full"};
}

Result Plan(Object *system, int64_t playerId, int maxShipments,
            std::optional<std::chrono::system_clock::time_point> deadline, const DroneStaging *drone,
            const std::atomic<int> *cancel) {
    CheckCancel(cancel);
    auto giveUpAt = deadline.value_or(std::chrono::system_clock::time_point::max());
    // The nodes: every holder of the player's that takes shipments, and where each transport is docked.
    game::Refs nodes = Holders(system, playerId);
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
    auto movable = [&](Object *job) { return Movable(system, playerId, job); };
    std::vector<Transport> transports;
    for (Object *ship : Ships(system)) {
        if (Owner(ship) != playerId || IsDrone(ship) || ForWhiteStarOnly(system, ship)) continue;
        int total = TradeCapacity(ship).second;
        int room = total;
        for (Object *job : Carried(ship)) {
            if (!movable(job)) room -= SlotsUsed(job);
        }
        Object *travel = TravelComponent(ship);
        auto routeOf = [&] {
            auto *route = Waypoints(ship);
            if (!route) throw std::invalid_argument("a transport's travel has no list of waypoints");
            return route->size;
        };
        if (room <= 0 || CarriesArtifact(ship) || reserved::Contains(ObjectId(ship)) || DockedObjectId(ship) < 0 ||
            !travel || IsTravelling(travel) || IsPreparingToDepart(travel) || routeOf() > 0) {
            continue;
        }
        transports.push_back(
            {ship, nodeOf(DockedObjectId(ship)), room, FuelUsePer5000Distance(ship), RushDiscount(system, ship)});
    }
    Result result;
    result.Nodes = nodes;
    if (transports.empty()) {
        result.Note = "no transport is docked and idle";
        return result;
    }

    // The shipments: those waiting on the player's holders that the player may pick up, and those already aboard an
    // idle transport, bound for a holder in this star. Artifacts and relics are left alone.
    std::vector<Shipment> waiting, aboard;
    // Where each shipment staged or regrouped for the drone is unloaded, by id: a holder in the reach (DroneGroups).
    std::map<int, int> droneStop;
    game::Refs reachHolders;
    if (drone) {
        for (Object *item : nodes) {
            if (drone->Reach.count(ObjectId(item))) reachHolders.push_back(item);
        }
    }
    std::optional<DroneGroups> groups;
    if (drone && drone->Stage) groups.emplace(system, *drone, reachHolders);
    objects::RefMap<int> regroup;
    if (groups) {
        for (auto &[job, to] : groups->Regroup(reachHolders, movable)) {
            if (!regroup.emplace(job, to).second)
                throw std::invalid_argument("An item with the same key has already been added.");
        }
    }
    std::set<int> regrouped;
    for (auto &[job, to] : regroup) regrouped.insert(ShipmentUid(job));
    std::map<int, int> realDestination;
    game::Refs holdersNow = nodes;
    for (Object *holder : holdersNow) {
        game::Refs jobs;
        for (Object *job : Jobs(holder)) {
            if (movable(job)) jobs.push_back(job);
        }
        std::stable_sort(jobs.begin(), jobs.end(),
                         [](Object *a, Object *b) { return ShipmentUid(a) < ShipmentUid(b); });
        for (Object *job : jobs) {
            int uid = ShipmentUid(job);
            int destination = nodeOf(Destination(job));
            auto moved = regroup.find(job);
            if (moved != regroup.end()) {
                destination = nodeOf(moved->second);
                droneStop[uid] = destination;
            } else if (drone && shipment_drone::IsWork(holder, job, drone->Reach)) {
                continue;
            } else if (groups && !drone->Reach.count(ObjectId(holder)) && drone->Reach.count(Destination(job)) &&
                       ResourceType(job) == 0) {
                int stage = groups->Stage(Destination(job), SlotsUsed(job));
                if (stage >= 0) {
                    destination = nodeOf(stage);
                    droneStop[uid] = destination;
                }
            }
            waiting.push_back({uid, nodeOf(ObjectId(holder)), -1, destination, SlotsUsed(job), Reward(job),
                               droneStop.count(uid) > 0});
            if (droneStop.count(uid)) realDestination[uid] = nodeOf(Destination(job));
        }
    }
    for (int t = 0; t < (int)transports.size(); t++) {
        for (Object *job : Carried(transports[t].Ship)) {
            if (movable(job)) {
                aboard.push_back({ShipmentUid(job), -1, t, nodeOf(Destination(job)), SlotsUsed(job), Reward(job)});
            }
        }
    }

    Paths paths = FindPaths(system, nodes, [](int) { return true; });
    result.Nodes = nodes;
    waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                                 [&](const Shipment &s) { return paths.D(s.Origin, s.Destination) >= Unreachable; }),
                  waiting.end());
    if (transports.size() > 2) {
        auto nearest = [&](const Transport &transport) {
            int64_t least = 0;
            for (size_t i = 0; i < waiting.size(); i++) {
                int64_t d = paths.D(transport.Start, waiting[i].Origin);
                least = i == 0 ? d : std::min(least, d);
            }
            return least;
        };
        std::stable_sort(transports.begin(), transports.end(),
                         [&](const Transport &a, const Transport &b) { return nearest(a) < nearest(b); });
        transports.resize(2);
    }
    if ((int)(waiting.size() + aboard.size()) > maxShipments) {
        int keep = std::max(0, maxShipments - (int)aboard.size());
        int ordinary = (int)std::count_if(waiting.begin(), waiting.end(),
                                          [&](const Shipment &s) { return !regrouped.count(s.Uid); });
        result.LeftForLater = std::max(0, ordinary - keep);
        std::vector<int> calledAt;
        for (const Transport &t : transports) calledAt.push_back(t.Start);
        for (const Shipment &s : aboard) calledAt.push_back(s.Destination);
        waiting = PickForRun(waiting, keep, calledAt, paths, regrouped);
    }
    std::vector<Shipment> all = aboard;
    all.insert(all.end(), waiting.begin(), waiting.end());
    result.Shipments = all;
    if (all.empty()) {
        result.Note = "no shipments to move";
        return result;
    }
    std::vector<int> freeRoom;
    for (Object *item : nodes) freeRoom.push_back(FreeOutpostCapacity(item));
    for (auto &[uid, node] : droneStop) {
        if (std::any_of(all.begin(), all.end(), [&](const Shipment &s) { return s.Uid == uid; })) freeRoom[node]--;
    }
    Search search(all, paths, freeRoom, giveUpAt, cancel);

    int m = (int)all.size();
    int aboardFirst = 0, aboardSecond = 0;
    for (int i = 0; i < m; i++) {
        aboardFirst |= all[i].CarriedBy == 0 ? 1 << i : 0;
        aboardSecond |= all[i].CarriedBy == 1 ? 1 << i : 0;
    }
    int waitingMask = ((1 << m) - 1) & ~aboardFirst & ~aboardSecond;
    // One transport takes every waiting shipment (on Argus's star, splitting between the two always cost more hydrogen,
    // 178 against 170 for 8 shipments and 197 against 178 for 12): whichever does it for less. A transport that already
    // holds shipments still delivers its own.
    std::vector<int> parts = transports.size() == 1 ? std::vector<int>{waitingMask} : std::vector<int>{waitingMask, 0};
    int64_t bestTotal = std::numeric_limits<int64_t>::max(), bestLongest = std::numeric_limits<int64_t>::max();
    int64_t bestLater = 0;
    std::optional<std::vector<Route>> bestRoutes;
    for (int part : parts) {
        Search::Outcome a = search.Best(transports[0], aboardFirst | part);
        Search::Outcome b = transports.size() > 1 ? search.Best(transports[1], aboardSecond | (waitingMask & ~part))
                                                  : Search::Outcome{};
        if (a.Cost >= Unreachable || b.Cost >= Unreachable) continue;
        int64_t total = a.Cost + b.Cost;
        int64_t longest = std::max(a.Cost, b.Cost);
        if (total < bestTotal || (total == bestTotal && longest < bestLongest)) {
            bestTotal = total;
            bestLongest = longest;
            bestLater = a.Later + b.Later;
            std::vector<Route> routes;
            for (auto *route : {&a.Route, &b.Route}) {
                if (*route && !(*route)->Stops.empty()) routes.push_back(**route);
            }
            bestRoutes = routes;
        }
    }
    if (!bestRoutes) {
        result.Note = "no plan moves every shipment";
        return result;
    }
    result.Routes = *bestRoutes;
    for (const Route &route : result.Routes) result.FuelFP3 += route.FuelFP3;
    result.LaterFuelFP3 = bestLater;
    // The search counts a shipment for the drone as delivered at its group's holder; there the run unloads it. Passing
    // its own destination on the way, the game delivers it there (LogicCapitalShip.DeliverJobs).
    std::set<int> stagedForDrone;
    for (Route &route : result.Routes) {
        dotnet::IntSet carried;
        for (Stop &stop : route.Stops) {
            carried.RemoveWhere([&](int uid) { return realDestination.at(uid) == stop.Node; });
            for (int uid : carried.Values()) {
                if (droneStop.at(uid) != stop.Node) continue;
                stop.Unload.push_back(uid);
                carried.Remove(uid);
                if (regrouped.count(uid))
                    result.DroneRegrouped++;
                else
                    result.DroneStaged++;
                if (stagedForDrone.insert(uid).second) result.DroneStagedUids.push_back(uid);
            }
            for (int uid : stop.Load) {
                if (droneStop.count(uid)) carried.Add(uid);
            }
        }
    }
    std::set<int> staged;
    for (const Route &route : result.Routes) {
        for (const Stop &stop : route.Stops) staged.insert(stop.Unload.begin(), stop.Unload.end());
    }
    result.Staged = (int)staged.size() - result.DroneStaged - result.DroneRegrouped;
    result.Delivered = (int)all.size() - (int)staged.size();
    for (const Shipment &shipment : all) {
        if (!staged.count(shipment.Uid)) result.Credits += shipment.Reward;
    }
    return result;
}

}  // namespace hades::pilot::shipment_plan
