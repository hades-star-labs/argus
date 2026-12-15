// The Miner's saved loadouts for tests (tooling/watcher-tests/LoadoutTests.cs): the account had none saved when the
// fixtures were recorded, so Saved saves the two the tests need on the player, as the player would in the game.
#pragma once

#include "fixture.hpp"

#include <functional>
#include <string>
#include <vector>

namespace hades::test {

// The module's index in the data tables (LogicDataTables.m_lstModuleData), by name.
int ModuleIndex(const std::string &name);
// A loadout as the game's ship screen saves one: each module in the slot of its place in the list, none quantum.
game::Object *Design(game::Object *ship, const std::string &name, const std::vector<std::string> &modules);
// The player's saved loadouts (ShipDesignLibrary.CustomShipDesigns): one added, those matching removed, all cleared.
void AddDesign(game::Object *player, game::Object *design);
void RemoveDesigns(game::Object *player, const std::function<bool(game::Object *design)> &match);
std::string DesignName(game::Object *design);

struct SavedLoadouts {
    Login login;
    game::Ref miner, mining, redStar;
};
// The scan 7 login with the Mining loadout (Mining Boost, Hydrogen Replicator) and the Red Star loadout (Mining Boost,
// Artifact Boost) saved for its Miner, which wears the Mining loadout.
SavedLoadouts Saved();
// Puts a loadout on as the game does once the server schedules the command, and plays until it shows.
void PutOn(const Login &login, game::Object *miner, game::Object *design);
// A new LogicCommandReplaceShipModulesFromDesign for the ship and loadout.
game::Object *NewRefit(game::Object *ship, game::Object *design);

}  // namespace hades::test
