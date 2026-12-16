// The game's own members the tests read and call, as the C# tests reach them through Logic.dll's types directly.
#pragma once

#include "game.hpp"
#include "game_objects.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::test {

namespace game = hades::game;
using game::Object;
using Vector2 = hades::pilot::objects::Vector2;

// Fixtures.Hex: a home star hex's axial cell.
std::pair<int, int> Hex(int number);

int64_t PlayerId(Object *player);              // LogicPlayer.Id
Object *Sector(Object *system, int q, int r);  // HexGrid.GetSector
int SectorQ(Object *sector);
int SectorR(Object *sector);
// LogicUnlockYellowStarSectorCommand's statics.
Object *AvailableScanner(Object *system, int64_t playerId, Object *sector);
int UnlockTime(Object *sector, Object *system);  // seconds
int CurrentSubtick(Object *system);
int CommandType(Object *command);  // virtual GetCommandType
std::string TypeName(Object *item);

// The star's ships and static objects, in id order (SortedShips.Values, SortedStaticObjects.Values).
game::Refs Ships(Object *system);
game::Refs StaticObjects(Object *system);
Object *Ship(Object *system, int id);
Object *StaticObject(Object *system, int id);
std::string ShipName(Object *ship);  // GetCapitalShipData().Name

// Fixtures.SetCredits and SetHydrogen: the player's stored credits or hydrogen set, ignoring the storage, with no
// income or spending recorded.
void SetCredits(Object *player, int credits);
void SetHydrogen(Object *player, int hydrogen);
// EconomyManager.AddCredits(amount, false, false, false, timestamp, Other), its later parameters as their defaults.
void AddCredits(Object *player, int amount, int timestamp);
int StoredCredits(Object *player);
int MaxCredits(Object *player);  // EconomyManager.MaxBCStorage
// The server's payment for research: AddCredits up to the storage, as ArtifactResearch income.
void PayResearch(Object *player, int amount);
int MaxHydrogen(Object *player);                // EconomyManager.MaxFuelStorageInt
void FastForward(Object *system, int seconds);  // LogicSolarSystem.FastForwardSystem
int SectorDataIndex(Object *sector);
// A sender as the server would run each command at the latest the scan job allows it: the client's checks, ServerInit,
// then scheduled delayTicks on (the Live senders of BrakeTests and MiningDutyTests). Each command sent is added to sent
// when one is given.
std::function<bool(Object *command)> ServerSender(Object *system, Object *player, int delayTicks,
                                                  std::vector<game::Handle> *sent = nullptr);
// A module's data name (m_data.Name), or empty for an empty slot.
std::string ModuleName(Object *module);
// A new LogicCommandSetMinerProgram for the Miner and the sectors' cells.
Object *NewMinerProgram(Object *miner, const game::Refs &sectors);
// A List<LogicTransportItem> (a holder's m_lstTradeJobs or a ship's m_lstCarriedJobs): its items, none for a null
// list; one added; one removed; and those matching removed (RemoveAll).
game::Refs Jobs(game::List<Object *> *list);
void AddJob(game::List<Object *> *list, Object *job);
void RemoveJob(game::List<Object *> *list, Object *job);
void RemoveJobs(game::List<Object *> *list, const std::function<bool(Object *job)> &match);
// A new ordinary shipment: new LogicTransportItem { ShipmentUID, ShipmentDestinationObjectId, ShipmentReward }.
Object *NewShipment(int uid, int destination, int reward);
// Fixtures.FreeResearchSlot: the station's last artifact not under research taken out of its slot.
void FreeResearchSlot(Object *station);
int TotalCapacityIncludingCbe(Object *ship);  // LogicCapitalShip.GetTotalCapacityIncludingCBE
// A sector's centre (GetCenterPosition on the star's grid).
Vector2 Centre(Object *system, Object *sector);
// LogicCommandSpeedUpSectorUnlock: a new one for a scanner, and its static cost in crystals.
Object *NewSpeedUpUnlock(Object *scanner);
int SpeedUpCost(Object *scanner);
int UnlockCost(Object *sector, Object *system);            // LogicUnlockYellowStarSectorCommand.GetCost
Object *NewUnlockSector(Object *sector, Object *scanner);  // a LogicUnlockYellowStarSectorCommand
// The hex a static object stands in (HexGrid.GetClosestCell of its position).
int HexOf(Object *system, Object *item);
// A component of a static object, by its class (GetLogicComponent<T>).
Object *Component(Object *item, const game::ClassName &type);

}  // namespace hades::test
