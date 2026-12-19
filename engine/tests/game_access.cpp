#include "game_access.hpp"

#include "game_names.hpp"
#include "home_star.hpp"

#include <stdexcept>

namespace hades::test {

namespace {

namespace names = hades::pilot::names;
namespace objects = hades::pilot::objects;

const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName Q{LogicSector, "q"};
const game::FieldName R{LogicSector, "r"};
const game::ClassName UnlockSector{"Logic", "Logic", "LogicUnlockYellowStarSectorCommand"};
const game::MethodName UnlockTimeMethod{UnlockSector, "GetUnlockTime", 2};
const game::MethodName AvailableScannerMethod{UnlockSector, "GetAvailableScannerToRevealSector", 3};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::MethodName GetCommandType{names::LogicCommand, "GetCommandType", 0};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName AddCreditsMethod{LogicEconomyManager, "AddCredits", 10};
const game::MethodName StoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::FieldName StoredFuelFP3{LogicEconomyManager, "m_storedFuelFP3"};
const game::MethodName UnlockCostMethod{UnlockSector, "GetCost", 2};
const game::MethodName NewUnlock{UnlockSector, ".ctor", 2};
const game::MethodName FastForwardSystem{names::LogicSolarSystem, "FastForwardSystem", 1};
const game::FieldName SectorDataIndexField{LogicSector, "SectorDataIndex"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::ClassName SpeedUpUnlock{"Logic", "Logic", "LogicCommandSpeedUpSectorUnlock"};
const game::MethodName NewSpeedUp{SpeedUpUnlock, ".ctor", 1};
const game::MethodName SpeedUpCostMethod{SpeedUpUnlock, "GetPremiumCurrencyCost", 1};

}  // namespace

std::pair<int, int> Hex(int number) {
    auto cell = hades::pilot::home_star::Cell(number);
    if (!cell) throw std::invalid_argument("no hex " + std::to_string(number));
    return *cell;
}

int64_t PlayerId(Object *player) { return game::Run<int64_t>(GetPlayerId, player); }

Object *Sector(Object *system, int q, int r) {
    return game::Run<Object *>(GetSector, HexGrid.Read<Object *>(system), q, r);
}

int SectorQ(Object *sector) { return Q.Read<int>(sector); }
int SectorR(Object *sector) { return R.Read<int>(sector); }

Object *AvailableScanner(Object *system, int64_t playerId, Object *sector) {
    return game::RunStatic<Object *>(AvailableScannerMethod, system, playerId, sector);
}

int UnlockTime(Object *sector, Object *system) { return game::RunStatic<int>(UnlockTimeMethod, sector, system); }

int CurrentSubtick(Object *system) { return names::CurrentSubtick(system); }

int CommandType(Object *command) { return game::CallVirtual<int>(command, GetCommandType); }

std::string TypeName(Object *item) { return objects::TypeName(item); }

game::Refs Ships(Object *system) { return objects::SortedValues(SortedShips.Read<Object *>(system)); }

game::Refs StaticObjects(Object *system) { return objects::StaticObjects(system); }

Object *Ship(Object *system, int id) { return objects::Ship(system, id); }

Object *StaticObject(Object *system, int id) { return objects::StaticObject(system, id); }

std::string ShipName(Object *ship) { return objects::NameOfData(objects::ShipData(ship)).value_or(""); }

void SetCredits(Object *player, int credits) {
    Object *economy = objects::Economy(player);
    int stored = game::Run<int>(StoredBC, economy);
    // ReportedIncomeType.Other is 2; LogicHydroSpendCategory.Other is 0.
    game::Run<void>(AddCreditsMethod, economy, credits - stored, false, false, false, -1, 2, (int64_t)0, -1, true,
                    (uint8_t)0);
}

void SetHydrogen(Object *player, int hydrogen) {
    StoredFuelFP3.Write<int>(objects::Economy(player), hydrogen * objects::FuelFPUnit());
}

int UnlockCost(Object *sector, Object *system) { return game::RunStatic<int>(UnlockCostMethod, sector, system); }

Object *NewUnlockSector(Object *sector, Object *scanner) {
    Object *command = UnlockSector.Get().CreateNewInstance();
    game::Run<void>(NewUnlock, command, sector, scanner);
    return command;
}

int HexOf(Object *system, Object *item) { return objects::HexAt(system, objects::Position(item)); }

Object *Component(Object *item, const game::ClassName &type) { return objects::Component(item, type); }

void AddCredits(Object *player, int amount, int timestamp) {
    game::Run<void>(AddCreditsMethod, objects::Economy(player), amount, false, false, false, timestamp, 2, (int64_t)0,
                    -1, false, (uint8_t)0);
}

int StoredCredits(Object *player) { return game::Run<int>(StoredBC, objects::Economy(player)); }

int MaxCredits(Object *player) {
    static const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
    return MaxBCStorage.Read<int>(objects::Economy(player));
}

void PayResearch(Object *player, int amount) {
    game::Run<void>(AddCreditsMethod, objects::Economy(player), amount, true, false, false, -1, 7, (int64_t)0, -1, true,
                    (uint8_t)0);
}

int MaxHydrogen(Object *player) {
    static const game::MethodName MaxFuelStorageInt{LogicEconomyManager, "get_MaxFuelStorageInt", 0};
    return game::Run<int>(MaxFuelStorageInt, objects::Economy(player));
}

void FastForward(Object *system, int seconds) { game::Run<void>(FastForwardSystem, system, seconds); }

int SectorDataIndex(Object *sector) { return SectorDataIndexField.Read<int>(sector); }

Object *NewSpeedUpUnlock(Object *scanner) {
    Object *command = SpeedUpUnlock.Get().CreateNewInstance();
    game::Run<void>(NewSpeedUp, command, scanner);
    return command;
}

int SpeedUpCost(Object *scanner) { return game::RunStatic<int>(SpeedUpCostMethod, scanner); }

Vector2 Centre(Object *system, Object *sector) {
    return game::Run<Vector2>(GetCenterPosition, sector, HexGrid.Read<Object *>(system));
}

std::function<bool(Object *command)> ServerSender(Object *system, Object *player, int delayTicks,
                                                  std::vector<game::Handle> *sent) {
    static const game::ClassName LogicCommandManager{"Logic", "Logic", "LogicCommandManager"};
    static const game::MethodName ScheduleCommand{LogicCommandManager, "ScheduleCommand", 2};
    static const game::MethodName GetCommandManager{names::LogicSolarSystem, "get_CommandManager", 0};
    static const game::FieldName PlayerIdField{names::LogicCommand, "m_playerId"};
    static const game::FieldName SkipSystemValidation{names::LogicCommand, "SkipSolarSystemValidationOnClient"};
    static const game::MethodName ServerInit{names::LogicCommand, "ServerInit", 1};
    // Held by refs: the sender outlives this call, and the collector may move the star and the player between sends.
    return [heldSystem = game::Ref(system), heldPlayer = game::Ref(player), delayTicks, sent](Object *command) {
        Object *system = heldSystem.Get(), *player = heldPlayer.Get();
        int64_t playerId = PlayerId(player);
        PlayerIdField.Write<int64_t>(command, playerId);
        if (!objects::IsValidForPlayer(command, player) ||
            (!SkipSystemValidation.Read<bool>(command) && !objects::IsValidForSolarSystem(command, system, playerId))) {
            return false;
        }
        game::CallVirtual<void>(command, ServerInit, player);
        game::Run<void>(ScheduleCommand, game::Run<Object *>(GetCommandManager, system), command,
                        CurrentSubtick(system) + delayTicks);
        if (sent) sent->emplace_back(command);
        return true;
    };
}

std::string ModuleName(Object *module) {
    static const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
    static const game::MethodName GetName{LogicData, "get_Name", 0};
    if (!module) return "";
    Object *data = objects::ModuleData(module);
    game::String *name = data ? game::Run<game::String *>(GetName, data) : nullptr;
    return name ? game::Text(name) : "";
}

Object *NewMinerProgram(Object *miner, const game::Refs &sectors) {
    static const game::ClassName SetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};
    static const game::MethodName NewSetMinerProgram{SetMinerProgram, ".ctor", 2};
    std::vector<int> cells;
    for (Object *sector : sectors) {
        cells.push_back(SectorQ(sector));
        cells.push_back(SectorR(sector));
    }
    Object *command = SetMinerProgram.Get().CreateNewInstance();
    game::Run<void>(NewSetMinerProgram, command, miner, objects::NewIntList(cells));
    return command;
}

namespace {
const game::ClassName GenericList{"mscorlib", "System.Collections.Generic", "List`1"};
const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};

game::Class TransportItemList() { return GenericList.Get().GetGeneric({LogicTransportItem.Get()}); }
}  // namespace

game::Refs Jobs(game::List<Object *> *list) { return list ? objects::ListItems(list, "jobs") : game::Refs{}; }

void AddJob(game::List<Object *> *list, Object *job) {
    auto add = TransportItemList().GetMethod("Add", 1).cast<void>();
    game::Invoke([&] { add[(Object *)list](job); });
}

void RemoveJob(game::List<Object *> *list, Object *job) {
    auto remove = TransportItemList().GetMethod("Remove", 1).cast<bool>();
    game::Invoke([&] { remove[(Object *)list](job); });
}

void RemoveJobs(game::List<Object *> *list, const std::function<bool(Object *job)> &match) {
    for (Object *job : Jobs(list)) {
        if (match(job)) RemoveJob(list, job);
    }
}

Object *NewShipment(int uid, int destination, int reward) {
    static const game::MethodName NewItem{LogicTransportItem, ".ctor", 0};
    static const game::FieldName Uid{LogicTransportItem, "ShipmentUID"};
    static const game::FieldName Destination{LogicTransportItem, "ShipmentDestinationObjectId"};
    static const game::FieldName Reward{LogicTransportItem, "ShipmentReward"};
    Object *item = LogicTransportItem.Get().CreateNewInstance();
    game::Run<void>(NewItem, item);
    Uid.Write<int>(item, uid);
    Destination.Write<int>(item, destination);
    Reward.Write<int>(item, reward);
    return item;
}

void FreeResearchSlot(Object *station) {
    static const game::ClassName LogicResearchComponent{"Logic", "Logic", "LogicResearchComponent"};
    static const game::ClassName ResearchItem{LogicResearchComponent, "ResearchItem"};
    static const game::FieldName Items{LogicResearchComponent, "m_lstResearchItems"};
    static const game::FieldName ItemArtifact{ResearchItem, "Artifact"};
    static const game::FieldName UnderResearch{ResearchItem, "isUnderResearch"};
    static const game::MethodName RemoveResearchItem{LogicResearchComponent, "RemoveResearchItem", 1};
    Object *research = objects::Component(station, LogicResearchComponent);
    Object *last = nullptr;
    for (Object *item : objects::ListItems(Items.Read<game::List<Object *> *>(research), "research items")) {
        if (ItemArtifact.Read<Object *>(item) && !UnderResearch.Read<bool>(item)) last = item;
    }
    if (!last) throw std::runtime_error("no artifact waits for research");
    game::Run<void>(RemoveResearchItem, research, last);
}

int TotalCapacityIncludingCbe(Object *ship) {
    static const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
    static const game::MethodName GetTotal{LogicCapitalShip, "GetTotalCapacityIncludingCBE", 0};
    return game::Run<int>(GetTotal, ship);
}

}  // namespace hades::test
