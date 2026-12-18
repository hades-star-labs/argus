#include "miner.hpp"

#include "game_names.hpp"
#include "home_star.hpp"

namespace hades::pilot::objects {

namespace {

const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName MiningSector{LogicMiningComponent, "m_miningSector"};
const game::FieldName LastAsteroidFieldId{LogicMiningComponent, "m_lastAsteroidFieldId"};
const game::FieldName CarriedHydrogenFP3{LogicMiningComponent, "CarriedHydrogenFP3"};
const game::FieldName AllowedMiningSectors{LogicMiningComponent, "AllowedMiningSectors"};
const game::MethodName GetIsMining{LogicMiningComponent, "get_IsMining", 0};
const game::MethodName TotalHydrogenCapacityFP3{LogicMiningComponent, "GetTotalHydroCapacityFP3", 0};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};

using game::Object;

Object *Mining(Object *ship) { return Component(ship, LogicMiningComponent); }

bool IsMining(Object *mining) { return game::Run<bool>(GetIsMining, mining); }

std::string Hex(Object *sector) {
    return sector ? "hex " + std::to_string(home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector)))
                  : "?";
}

Object *ClosestCell(Object *system, Vector2 position) {
    return game::Run<Object *>(GetClosestCell, HexGrid.Read<Object *>(system), position);
}

}  // namespace

bool MinerBusy(Object *miner) {
    Object *travel = TravelComponent(miner);
    return IsMining(Mining(miner)) || (travel && (IsTravelling(travel) || IsPreparingToDepart(travel)));
}

std::vector<int> ProgramHexes(Object *miner) {
    std::vector<int> hexes;
    Object *mining = Mining(miner);
    auto *sectors = mining ? AllowedMiningSectors.Read<game::List<int> *>(mining) : nullptr;
    for (int i = 0; sectors && i + 1 < sectors->size; i += 2) {
        hexes.push_back(home_star::Number(sectors->items->m_Items[i], sectors->items->m_Items[i + 1]));
    }
    return hexes;
}

std::string DescribeMiner(Object *system, Object *miner) {
    Object *mining = Mining(miner);
    Object *at = ClosestCell(system, Position(miner));
    int lastField = LastAsteroidFieldId.Read<int>(mining);
    Object *target = lastField >= 0 ? StaticObject(system, lastField) : nullptr;
    std::string doing;
    if (IsMining(mining)) {
        Object *sector = MiningSector.Read<Object *>(mining);
        doing = "mining " + Hex(sector ? sector : at);
    } else if (MinerBusy(miner)) {
        doing = target ? "on its way to an asteroid in " + Hex(ClosestCell(system, Position(target)))
                       : "on its way to unload at a planet";
    } else {
        doing = "waiting for orders";
    }
    std::string text = "Miner " + std::to_string(ShipUpgradeLevel.Read<int>(miner) + 1) + " in " + Hex(at) + ": " +
                       doing + ", " + std::to_string(CarriedHydrogenFP3.Read<int>(mining) / FuelFPUnit()) + " of " +
                       std::to_string(game::Run<int>(TotalHydrogenCapacityFP3, mining) / FuelFPUnit()) +
                       " hydrogen aboard";
    std::vector<int> program = ProgramHexes(miner);
    if (!program.empty()) {
        text += "; program hexes ";
        for (size_t i = 0; i < program.size(); i++) text += (i ? ", " : "") + std::to_string(program[i]);
    }
    return text;
}

}  // namespace hades::pilot::objects
