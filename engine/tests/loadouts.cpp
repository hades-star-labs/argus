#include "loadouts.hpp"

#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "rules.hpp"

#include <doctest.h>

namespace hades::test {

namespace objects = pilot::objects;
namespace miner_loadout = pilot::miner_loadout;

namespace {
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName ModuleData{LogicDataTables, "m_lstModuleData"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetName{LogicData, "get_Name", 0};
const game::ClassName ShipDesign{"Logic", "Logic", "LogicShipDesign"};
const game::MethodName NewShipDesign{ShipDesign, ".ctor", 0};
const game::FieldName CustomName{ShipDesign, "CustomName"};
const game::FieldName ShipDataIdx{ShipDesign, "ShipDataIdx"};
const game::FieldName Modules{ShipDesign, "Modules"};
const game::FieldName ModulesSlotIndex{ShipDesign, "ModulesSlotIndex"};
const game::FieldName ModulesQuantumTypes{ShipDesign, "ModulesQuantumTypes"};
const game::MethodName GetShipDesignLibrary{pilot::names::LogicHumanPlayer, "get_ShipDesignLibrary", 0};
const game::ClassName ShipDesignLibrary{"Logic", "Logic", "LogicPlayerShipDesignLibrary"};
const game::FieldName CustomShipDesigns{ShipDesignLibrary, "CustomShipDesigns"};
const game::ClassName GenericList{"mscorlib", "System.Collections.Generic", "List`1"};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::MethodName NewReplaceModules{ReplaceModules, ".ctor", 2};
const game::ClassName LogicMiningComponent{"Logic", "Logic", "LogicMiningComponent"};

game::List<game::Object *> *Designs(game::Object *player) {
    return CustomShipDesigns.Read<game::List<game::Object *> *>(
        game::Run<game::Object *>(GetShipDesignLibrary, player));
}

game::Class DesignList() { return GenericList.Get().GetGeneric({ShipDesign.Get()}); }
}  // namespace

int ModuleIndex(const std::string &name) {
    auto *list = ModuleData.Read<game::List<game::Object *> *>(objects::Tables());
    for (int i = 0; i < list->size; i++) {
        game::String *data = game::Run<game::String *>(GetName, list->items->m_Items[i]);
        if (data && game::Text(data) == name) return i;
    }
    return -1;
}

game::Object *Design(game::Object *ship, const std::string &name, const std::vector<std::string> &modules) {
    game::Object *design = ShipDesign.Get().CreateNewInstance();
    game::Run<void>(NewShipDesign, design);
    CustomName.Write(design, (game::Object *)game::NewString(name));
    ShipDataIdx.Write<int>(design, objects::DataIndex(objects::Data(ship)));
    std::vector<int> indexes, slots, quantum;
    for (size_t i = 0; i < modules.size(); i++) {
        indexes.push_back(ModuleIndex(modules[i]));
        slots.push_back((int)i);
        quantum.push_back(0);
    }
    Modules.Write(design, objects::NewIntList(indexes));
    ModulesSlotIndex.Write(design, objects::NewIntList(slots));
    ModulesQuantumTypes.Write(design, objects::NewIntList(quantum));
    return design;
}

void AddDesign(game::Object *player, game::Object *design) {
    auto add = DesignList().GetMethod("Add", 1).cast<void>();
    game::Object *list = (game::Object *)Designs(player);
    game::Invoke([&] { add[list](design); });
}

void RemoveDesigns(game::Object *player, const std::function<bool(game::Object *design)> &match) {
    auto *list = Designs(player);
    auto remove = DesignList().GetMethod("Remove", 1).cast<bool>();
    for (game::Object *design : objects::ListItems(list, "designs")) {
        if (match(design)) game::Invoke([&] { remove[(game::Object *)list](design); });
    }
}

std::string DesignName(game::Object *design) {
    auto *name = CustomName.Read<game::String *>(design);
    return name ? game::Text(name) : "";
}

SavedLoadouts Saved() {
    Login login = Load(Scan7DryRun);
    game::Object *miner = nullptr;
    for (game::Object *ship : Ships(login.system)) {
        if (objects::Owner(ship) == PlayerId(login.player) && Component(ship, LogicMiningComponent)) {
            REQUIRE(!miner);
            miner = ship;
        }
    }
    REQUIRE(miner);
    game::Object *mining = Design(miner, miner_loadout::Mining, {"MiningBoost", "HydroReplicator"});
    game::Object *redStar = Design(miner, miner_loadout::RedStar, {"MiningBoost", "ArtifactBoost"});
    AddDesign(login.player, mining);
    AddDesign(login.player, redStar);
    REQUIRE_MESSAGE(miner_loadout::Wears(miner, mining),
                    "the recorded Miner wears Mining Boost and Hydrogen Replicator");
    return {login, miner, mining, redStar};
}

game::Object *NewRefit(game::Object *ship, game::Object *design) {
    game::Object *command = ReplaceModules.Get().CreateNewInstance();
    game::Run<void>(NewReplaceModules, command, ship, design);
    return command;
}

void PutOn(const Login &login, game::Object *miner, game::Object *design) {
    game::Handle command(NewRefit(miner, design));
    REQUIRE_MESSAGE(Sender(login.system, login.player)(command.Get()), "the client sends it");
    Play(login.system, 2, [](double) {}, [&] { return miner_loadout::Wears(miner, design); });
    REQUIRE_MESSAGE(miner_loadout::Wears(miner, design), "the Miner wears the " << DesignName(design) << " loadout");
}

}  // namespace hades::test
