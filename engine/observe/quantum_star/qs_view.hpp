// The Quantum Star as the service records it during a flare-up: the star's timers and counters
// (LogicQuantumStarInstanceData), each member's link gate and the artifacts it holds, the Ice Planet's boosts, the
// star's log (LogicSolarSystem.SystemLog) and a per-player tally of it. Read through the game's own objects by name.
#pragma once

#include "game.hpp"
#include "service_state.hpp"

#include <map>
#include <optional>
#include <string>

namespace hades::pilot::qs_view {

// Whether the star has Quantum Star data (LogicSolarSystem.QuantumStar not null).
bool IsQuantumStar(game::Object *system);

// The document; `objects` adds every static object and ship with its class and owner, for finding how the star's
// parts appear.
service::Json State(game::Object *system, bool objects = false);
// A shipment (LogicTransportItem), as the document gives a gate's artifacts: its id (ShipmentUID), the artifact's
// module type and level when it is one, its Quantum Credits and the slots it takes.
service::Json Item(game::Object *item);

// What happens to the star's ships, found as the replay rebuild finds losses, stepped every few hundred ms so the last
// damager is the one that finished a ship:
// - kill: a Cerberus ship (owner 0) a player damaged, gone since the last step, credited to its LastDamagerPlayerId
//   (the player the game gives the kill's Quantum Star influence);
// - loss: a player's Transport, Miner or Battleship turning DestroyedPendingJump (drones are not counted);
// - jump: a player's Transport, Miner or Battleship new in the star; refresh: one destroyed and back
//   (LogicCommandRefreshQSShip). Both carry the hydrogen it cost: the game's GetCorpStarJumpCostForShip, the Red Star
//   table's QSJumpCosts for the ship type at the jumping player's own highest Red Star level (LogicPlayerInfo.RSLevel);
//   none while the level is unknown, as it is for every player but the logged-in one.
// Ships in the star at the first step, or after the server replaced the star, are taken as present, not jumped.
class KillTracker {
public:
    // The events since the last step: {kind, time (Unix s), ship, level, owner, by, cost}, players as {id, name}.
    // `now` replaces the clock's time, for a star rebuilt from a recording.
    service::Json Step(game::Object *system, std::optional<int64_t> at = std::nullopt);

private:
    struct Seen {
        std::string name;
        int level;
        int64_t owner;
        int64_t lastDamager;
        bool destroyed;
    };
    std::map<int, Seen> alive_;
    int64_t star_ = 0;
    bool baseline_ = true;
};

// LogicCommandActivateStargate.GetCorpStarJumpCostForShip for a player of the given Red Star level (1 + their highest
// Red Star, as LogicPlayerInfo.RSLevel holds it): the level kept within 1 and NumLevels - 1, then the Red Star table's
// QSJumpCosts_T, _M or _B (by ship data index 0, 1, other) at that index. The RedStar entry's first row is level 0
// (the tutorial Red Star), so index n is the #RSn row: an RS11 player pays #RS11's 25,600 for a Battleship, as the
// user does (15 December 2026).
int JumpCost(int shipDataIndex, int rsLevel);

// Hit points dealt and taken, from hooks on the game's ApplyDamage (LogicCapitalShip, LogicCerberusStation), counted
// while Count(true): what a ship's shields and hull took, and a base's shield and hull lost. Per player:
// toCerberus (damage to Cerberus ships), toBases, and received (damage to their ships from Cerberus). The same hooks
// count hydrogen, from LogicMiningComponent.AddHydrogenFP3 and LogicSolarSystem.AddHydrogenFromMiningToPlayer:
// hydrogenMined (taken from hydrogen fields by the player's Miners), hydrogenUploaded (by a Hydrogen Upload module)
// and hydrogenDelivered (by a Miner at the player's planet).
void InstallDamageHooks();

// The Red Star level of each member of the corporation, which the star's player list leaves 0 for all but the
// logged-in player: read from LogicMessageAllianceInfo (the answer to LogicMessageAskForAllianceInfo) by a hook on
// its handler, kept for the process, by player id. PlayerNames and the document's players use it where the star has
// none. ReadAllianceInfo reads one message and returns the levels it gave.
void InstallAllianceHook();
// The corporation whose Quantum Star this is (LogicQuantumStarInstanceData.AllianceID).
int64_t AllianceOf(game::Object *system);
std::map<int64_t, int> ReadAllianceInfo(game::Object *message);
std::map<int64_t, int> MemberRSLevels();
void Count(bool on);
// The totals since the last Take, per player id: {toCerberus, toBases, received, hydrogenMined, hydrogenUploaded,
// hydrogenDelivered}; then zeroed, but for a part of a unit of hydrogen mined.
service::Json TakeDamage();

}  // namespace hades::pilot::qs_view
