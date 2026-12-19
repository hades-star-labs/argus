// What the user clicks for in the viewer, carried out in the login under way: an order comes in over the control link
// (any thread), waits in a queue, and the login's next step (Ticker::Step, on the client's thread) makes the game's
// command for it and sends it, past the tap's gate for that one command (tap::AllowClicked). Orders:
// - move: one of the account's own ships to an object of the star, by the route the game's client gives it;
// - gate: a Quantum Star gate's artifact loaded onto, and or one unloaded from, a transport docked at it;
// - load: a shipment waiting at an object (the fire planet's credits in a flare-up) loaded onto a transport there;
// - jump: a ship at a gate jumped between the home star and the Quantum Star (LogicCommandActivateStargate), as the
//   client's JumpToQuantumStarDialog sends it;
// - drone: the shipment drone launched from the transport that carries it toward an object in the home star;
// - rocket: a Miner's rocket (the HydroRocket module) fired at a ship or object.
// The answer says what was sent, or why nothing was.
#pragma once

#include "game.hpp"
#include "service_state.hpp"

#include <chrono>
#include <string>

namespace hades::pilot::orders {

// The order's answer: {"note": ...} once sent, {"error": ...} when refused, or a refusal when no step carries it out
// within `wait`.
service::Json Carry(const service::Json &order, std::chrono::milliseconds wait);

// From the login's step: carries out the orders waiting, in the client's current star.
void Step(game::Object *app);

// What the viewer's orders may name in the star: {star: home, quantum or other; ships: the account's own ships, each
// {id, kind, docked, aboard: its shipments (qs_view::Item), jump: {to: quantum or home, hydrogen} when it may jump,
// drone: {hydrogen} on the shipment drone's carrier while its drone is in, rocket: {} on a Miner with a rocket};
// gates: the account's Quantum Star gates, {id, max, artifacts}; shipments: the Quantum Credits waiting for the
// account, {holder, uid, quantumCredits, slots}}.
service::Json Controls(game::Object *system, game::Object *player);

// The order's command in a star, built as Step builds it, or why there is none: for tests.
struct Built {
    game::Handle Command;
    std::string Error;
    std::string Note;
};
Built Build(game::Object *system, game::Object *player, const service::Json &order);

}  // namespace hades::pilot::orders
