// The game's objects as the pilot's rules read them: ships, static objects, their components, the player's economy and
// the data tables. Each is a name checked at start (game.hpp) and a call or read on it, so the rules read like the C#
// they port.
#pragma once

#include "game.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace hades::pilot::objects {

namespace game = hades::game;
using game::Object;

// LogicVector2, as the game passes it by value.
struct Vector2 {
    int32_t x, y;
};

// LogicWaypoint: a struct, which a ship's route keeps by value, of the runtime's layout (game::WaypointSize). Its
// size is checked against the runtime's (CheckWaypointSize; Waypoints checks it).
struct Waypoint {
    alignas(8) uint8_t bytes[game::WaypointSize];
};
void CheckWaypointSize();
int FinalWaypointObjectId(const Waypoint &waypoint);
Vector2 FinalPosition(const Waypoint &waypoint);
Vector2 NextPosition(const Waypoint &waypoint);

extern const game::ClassName LogicGameObject;
extern const game::ClassName LogicStaticObject;
extern const game::ClassName LogicSpaceBuilding;
extern const game::ClassName LogicCapitalShip;
extern const game::ClassName LogicMiningComponent;
extern const game::ClassName LogicResearchComponent;
extern const game::ClassName LogicWarpLaneComponent;
extern const game::ClassName LogicWaypointTravelComponent;
extern const game::ClassName LogicCommandSetMinerProgram;

// A map and a set keyed by game object. An object's address is no key on a runtime whose collector moves objects
// (game::Ref), so these keep references in the order they were added and find one by its address now. They hold a
// handful (a star's sectors, planets, a hold's jobs): a search is a scan.
template <typename V>
class RefMap {
public:
    using Entry = std::pair<game::Ref, V>;
    using iterator = typename std::vector<Entry>::iterator;
    iterator begin() { return entries_.begin(); }
    iterator end() { return entries_.end(); }
    iterator find(Object *key) {
        return std::find_if(entries_.begin(), entries_.end(),
                            [&](const Entry &entry) { return entry.first.Get() == key; });
    }
    size_t count(Object *key) { return find(key) == end() ? 0 : 1; }
    std::pair<iterator, bool> emplace(Object *key, V value) {
        auto found = find(key);
        if (found != end()) return {found, false};
        entries_.emplace_back(key, std::move(value));
        return {entries_.end() - 1, true};
    }
    V &operator[](Object *key) { return emplace(key, V{}).first->second; }

private:
    std::vector<Entry> entries_;
};

class RefSet {
public:
    RefSet() = default;
    template <typename It>
    RefSet(It first, It last) {
        for (; first != last; ++first) insert(*first);
    }
    game::Refs::const_iterator begin() const { return items_.begin(); }
    game::Refs::const_iterator end() const { return items_.end(); }
    size_t count(Object *item) const {
        return std::any_of(items_.begin(), items_.end(), [&](const game::Ref &ref) { return ref.Get() == item; }) ? 1
                                                                                                                  : 0;
    }
    bool insert(Object *item) {
        if (count(item)) return false;
        items_.emplace_back(item);
        return true;
    }

private:
    game::Refs items_;
};

// A game List<T>'s items, objects as references (game::Ref: the collector may move them), and one of them; both
// throw for a null list, the second for an index out of range, as .NET throws.
template <typename T>
std::vector<game::Stored<T>> ListItems(game::List<T> *list, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    std::vector<game::Stored<T>> items;
    items.reserve(list->size);
    // The items array is read again for each: keeping a reference may collect, which moves it.
    for (int i = 0; i < list->size; i++) items.emplace_back(list->items->m_Items[i]);
    return items;
}
template <typename T>
T ListAt(game::List<T> *list, int index, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    if (index < 0 || index >= list->size) {
        throw std::out_of_range(std::string("no entry ") + std::to_string(index) + " in " + what);
    }
    return list->items->m_Items[index];
}
// A game Dictionary<K, V>'s value for a key, or none, read from its entries as .NET lays them out (_buckets, _entries,
// _count first; each entry its hash, next, key and value, a freed one with next below -1). Null for a null dictionary.
template <typename K, typename V>
std::optional<V> DictionaryGet(Object *dictionary, K key) {
    std::optional<V> found;
    game::ForEachEntry<K, V>(dictionary, [&](K k, V v) {
        if (!found && k == key) found = v;
    });
    return found;
}

// A string[]'s items; none for null.
std::vector<std::string> Strings(game::Array<game::String *> *array);
// LogicData.Name; none for null data or a null name.
std::optional<std::string> NameOfData(Object *data);

// LogicGameObject.
int ObjectId(Object *item);
int64_t Owner(Object *item);
Object *Data(Object *item);
// LogicGameObject.GetLogicComponent<T>: the first component whose class is exactly `type`, or null.
Object *Component(Object *item, const game::ClassName &type);
// LogicData.DataIndex.
int DataIndex(Object *data);

// LogicSolarSystem.
// The values of a SortedList<int, T>, as the game keeps a star's objects.
game::Refs SortedValues(Object *sorted);
game::Refs StaticObjects(Object *system);  // SortedStaticObjects.Values
// The hex number (HomeStar.Number) of the sector closest to a position (HexGrid.GetClosestCell).
int HexAt(Object *system, Vector2 position);
Vector2 Position(Object *item);  // LogicGameObject.GetPosition
Object *Ship(Object *system, int id);
Object *StaticObject(Object *system, int id);
bool IsYellowStar(Object *system);
bool IsRedStar(Object *system);
bool IsWhiteStar(Object *system);

// LogicCapitalShip.
Object *ShipData(Object *ship);  // GetCapitalShipData
bool IsDrone(Object *ship);      // GetCapitalShipData().IsDrone
// GetTradeJobCapacity: slots used and slots in all.
std::pair<int, int> TradeCapacity(Object *ship);
game::List<Object *> *CarriedJobs(Object *ship);  // m_lstCarriedJobs
Object *FindModule(Object *ship, int moduleId);
Object *TravelComponent(Object *ship);          // GetWaypointTravelComponent
game::List<Waypoint> *Waypoints(Object *ship);  // its m_waypoints, or null
int DockedObjectId(Object *ship);
// A ship for White Stars only (the game's IsWSOnlyShip: "This ship cannot be used outside of White Stars"), or one
// docked at the White Star Scanner for the corporation's search: the jobs leave it alone.
bool ForWhiteStarOnly(Object *system, Object *ship);
Object *ShipSystem(Object *ship);  // m_solarSystem

// LogicStaticObject and LogicSpaceBuilding.
bool SupportsShipments(Object *item);  // virtual
bool IsUnderConstruction(Object *building);

// LogicTransportItem.
bool IsArtifactButNotRelic(Object *item);
Object *Artifact(Object *item);
int ShipmentUid(Object *item);
int ArtifactLevel(Object *item);  // Artifact.ModuleRSLevel_ZeroBased

// LogicModule and LogicModuleData.
Object *ModuleData(Object *module);  // m_data
// The ship's Miner rocket (the HydroRocket module), or null.
Object *HydroRocket(Object *ship);
// A player's corporation as the star knows it (LogicPlayerInfo.AllianceID in m_lstAllPlayersInThisSystem), 0 for none;
// nothing for owner 0 (Cerberus) or a player the star does not list.
std::optional<int64_t> AllianceOf(Object *system, int64_t playerId);

// Shipments (LogicTransportItem) and their holders.
game::List<Object *> *TradeJobs(Object *holder);  // m_lstTradeJobs, which may be null
int Reward(Object *item);                         // ShipmentReward
int Destination(Object *item);                    // ShipmentDestinationObjectId
int ResourceType(Object *item);                   // ShipmentResourceType
bool IsRelic(Object *item);
int64_t RestrictPickup(Object *item);     // RestrictPickupToPlayerId
int SlotsUsed(Object *item);              // GetSlotsUsed
int MaxShipments(Object *holder);         // virtual GetMaxShipments
int ShipmentSlotsUsed(Object *holder);    // virtual GetCurrentShipmentSlotsUsed
int FreeOutpostCapacity(Object *holder);  // LogicUnloadJobFromFleetCommand.GetFreeOutpostCapacity
bool IsAsteroidField(Object *item);
bool IsMoon(Object *item);
Vector2 DockPosition(Object *item);      // GetDockPosition(0)
int Distance(Vector2 from, Vector2 to);  // LogicVector2.distance
bool PassesThroughEmptySector(Object *system, Vector2 from, Vector2 to);
int FuelUsePer5000Distance(Object *ship);
int FuelFPUnit();  // LogicEconomyManager.FuelFPUnit
bool IsTravelling(Object *travel);
bool IsPreparingToDepart(Object *travel);
// The ship's modules, a null for each empty slot; none when it has no slots.
game::Refs SlotModules(Object *ship);
int ModuleLevel(Object *module);  // ZeroBasedUpgradeLevel
// A new game List<int> holding the values.
Object *NewIntList(const std::vector<int> &values);
// An empty List<LogicGameObject>, for the game to fill.
game::List<Object *> *NewGameObjectList();
// The holder's data's name (LogicData.Name), none when it has no data or the name is null; a planet's from its planet
// data (getPlanetData).
std::optional<std::string> DataName(Object *item);
// The object's class name alone, as .NET's GetType().Name gives it.
std::string TypeName(Object *item);

// LogicHumanPlayer and its economy.
Object *Economy(Object *player);
int StoredCredits(Object *player);      // EconomyManager.StoredBC
int StoredHydrogenFP3(Object *player);  // EconomyManager.StoredFuelFP3

// LogicDataTables.
Object *Tables();
Object *Globals();
Object *ResearchStationData();

// LogicCommand's own checks, called virtually as the game calls them.
bool IsValidForSolarSystem(Object *command, Object *system, int64_t playerId);
bool IsValidForPlayer(Object *command, Object *player);

}  // namespace hades::pilot::objects
