#include "orders.hpp"

#include "callbacks.hpp"
#include "home_live.hpp"
#include "shipment_drone.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "log.hpp"
#include "program_parts.hpp"
#include "qs_view.hpp"
#include "rules.hpp"
#include "tap.hpp"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

namespace hades::pilot::orders {

namespace {

using game::Object;
using service::Json;
using namespace objects;

const game::ClassName QSArtifactCommand{"Logic", "Logic", "LogicCommandLoadOrUnloadQSArtifact"};
// (jobToLoad, jobToUnload, gate, transport). The jobs are positions, -1 for none: the artifact to load in the gate's
// storage (FindJobOnGate), the one to unload among the transport's carried jobs (FindJobOnFleet).
const game::MethodName NewQSArtifactCommand{QSArtifactCommand, ".ctor", 4};
const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::MethodName NewLoadJob{LoadJob, ".ctor", 2};
const game::FieldName LoadJobUids{LoadJob, "m_jobUids"};
const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};
const game::ClassName TransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::FieldName ShipmentUid{TransportItem, "ShipmentUID"};
const game::ClassName ArtifactStorage{"Logic", "Logic", "LogicArtifactStorageComponent"};
const game::FieldName StoredArtifacts{ArtifactStorage, "m_lstStoredArtifacts"};
const game::ClassName StoredArtifact{ArtifactStorage, "StoredArtifact"};
const game::FieldName StoredItem{StoredArtifact, "TransportItem"};
const game::FieldName MaxArtifacts{ArtifactStorage, "MaxArtifacts"};
const game::FieldName QuantumCredits{TransportItem, "QuantumCreditReward"};
const game::FieldName ShipmentSlots{TransportItem, "ShipmentSlots"};
const game::FieldName RestrictPickup{TransportItem, "RestrictPickupToPlayerId"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
// (ships, follow, target star, going to a Red Star, returning from one, the gate, the target must be home, player).
const game::ClassName StargateCommand{"Logic", "Logic", "LogicCommandActivateStargate"};
const game::MethodName NewStargate{StargateCommand, ".ctor", 8};
const game::ClassName HydrogenCostCommand{"Logic", "Logic", "LogicHydrogenFPCostCommand"};
const game::FieldName HydrogenCostFP3{HydrogenCostCommand, "m_hydrogenCostFP3"};
const game::ClassName GenericList{"mscorlib", "System.Collections.Generic", "List`1"};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::MethodName NewActivateModule{ActivateModule, ".ctor", 3};

// The position of the shipment among the items, -1 when it is not there or none was asked for.
int Position(game::List<Object *> *items, int uid, Object *(*item)(Object *)) {
    for (int i = 0; uid >= 0 && items && i < items->size; i++) {
        Object *entry = item(items->items->m_Items[i]);
        if (entry && ShipmentUid.Read<int>(entry) == uid) return i;
    }
    return -1;
}

struct Waiting {
    Json order;
    Json answer;
    bool done = false;
    bool dropped = false;
};

std::mutex lock;
std::condition_variable answered;
std::deque<std::shared_ptr<Waiting>> queue;

// An order given to the client, its answer waiting for the tap to pass the command (tap::ClickedOutcome).
struct Sending {
    std::shared_ptr<Waiting> waiting;
    game::Handle command;
    std::string note;
};
// Only the login's own thread (Step) uses it.
std::vector<Sending> sending;

void Answer(const std::shared_ptr<Waiting> &waiting, Json answer) {
    {
        std::lock_guard guard(lock);
        waiting->answer = std::move(answer);
        waiting->done = true;
    }
    answered.notify_all();
}

std::string Name(Object *item, bool ship = false) {
    std::optional<std::string> name = ship ? NameOfData(ShipData(item)) : DataName(item);
    return name.value_or("object") + " " + std::to_string(ObjectId(item));
}

int Int(const Json &order, const char *key, int otherwise) {
    return order.contains(key) && order[key].is_number_integer() ? order[key].get<int>() : otherwise;
}

}  // namespace

Json Controls(Object *system, Object *player) {
    int64_t me = names::PlayerId(player);
    std::string star = names::SolarSystemId.Read<int64_t>(system) == names::HomeSolarSystemId(player) ? "home"
                       : qs_view::IsQuantumStar(system)                                               ? "quantum"
                                                                                                      : "other";
    Json ships = Json::array();
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) != me || IsDrone(ship)) continue;
        Json aboard = Json::array();
        auto *jobs = CarriedJobs(ship);
        for (int i = 0; jobs && i < jobs->size; i++) aboard.push_back(qs_view::Item(jobs->items->m_Items[i]));
        Json one = {{"id", ObjectId(ship)},
                    {"kind", NameOfData(ShipData(ship)).value_or("")},
                    {"docked", DockedObjectId(ship)},
                    {"aboard", aboard}};
        // A jump it may make now, from a gate, between the home star and the Quantum Star: where to and its hydrogen.
        if (star != "other" && DockedObjectId(ship) >= 0) {
            try {
                Built jump = Build(system, player, {{"kind", "jump"}, {"ship", ObjectId(ship)}});
                if (jump.Command.Get()) {
                    one["jump"] = {{"to", star == "home" ? "quantum" : "home"},
                                   {"hydrogen", HydrogenCostFP3.Read<int>(jump.Command.Get()) / 1000}};
                }
            } catch (const std::exception &) {
            }
        }
        // A Miner rocket aboard: the game decides at the click whether it may fire (hydrogen aboard, the target).
        if (star != "other" && HydroRocket(ship)) one["rocket"] = Json::object();
        // The shipment drone's carrier, while its drone is in: the launch's hydrogen.
        if (star == "home" && ship == shipment_drone::Carrier(system, me) && !shipment_drone::Live(system, me)) {
            one["drone"] = {{"hydrogen", shipment_drone::LaunchHydrogen(system, ship)}};
        }
        ships.push_back(one);
    }
    Json gates = Json::array(), shipments = Json::array();
    for (Object *item : StaticObjects(system)) {
        Object *storage = star == "quantum" && Owner(item) == me ? Component(item, ArtifactStorage) : nullptr;
        if (storage) {
            Json artifacts = Json::array();
            auto *list = StoredArtifacts.Read<game::List<Object *> *>(storage);
            for (int i = 0; list && i < list->size; i++) {
                if (Object *stored = StoredItem.Read<Object *>(list->items->m_Items[i]))
                    artifacts.push_back(qs_view::Item(stored));
            }
            gates.push_back(
                {{"id", ObjectId(item)}, {"max", MaxArtifacts.Read<int>(storage)}, {"artifacts", artifacts}});
        }
        auto *jobs = TradeJobs(item);
        for (int i = 0; jobs && i < jobs->size; i++) {
            Object *job = jobs->items->m_Items[i];
            if (RestrictPickup.Read<int64_t>(job) != me || QuantumCredits.Read<int>(job) <= 0) continue;
            shipments.push_back({{"holder", ObjectId(item)},
                                 {"uid", ShipmentUid.Read<int>(job)},
                                 {"quantumCredits", QuantumCredits.Read<int>(job)},
                                 {"slots", ShipmentSlots.Read<int>(job)}});
        }
    }
    return {{"star", star}, {"ships", ships}, {"gates", gates}, {"shipments", shipments}};
}

Built Build(Object *system, Object *player, const Json &order) {
    Built built;
    std::string kind = order.value("kind", "");
    std::string star = order.value("star", "");
    if (star == "home" && names::SolarSystemId.Read<int64_t>(system) != names::HomeSolarSystemId(player)) {
        built.Error = "the game is not in the home star now";
        return built;
    }
    if (star == "quantum" && !qs_view::IsQuantumStar(system)) {
        built.Error = "the game is not in the Quantum Star now";
        return built;
    }
    Object *ship = Ship(system, Int(order, "ship", -1));
    if (!ship || Owner(ship) != names::PlayerId(player)) {
        built.Error = "no ship of the account's by that id in this star";
        return built;
    }
    if (kind == "move") {
        Object *to = StaticObject(system, Int(order, "to", -1));
        if (!to) {
            built.Error = "no object by that id in this star";
            return built;
        }
        std::optional<lane_route::Move> move = lane_route::For(ship, to);
        if (!move) {
            built.Error = Name(ship, true) + " is already there, or the game's client would send no such move";
            return built;
        }
        built.Command = std::move(move->Command);
        built.Note = "moving " + Name(ship, true) + " to " + Name(to);
    } else if (kind == "gate") {
        int gate = Int(order, "gate", -1), load = Int(order, "load", -1), unload = Int(order, "unload", -1);
        if (load < 0 && unload < 0) {
            built.Error = "nothing to load or unload";
            return built;
        }
        Object *holder = StaticObject(system, gate);
        Object *storage = holder ? Component(holder, ArtifactStorage) : nullptr;
        if (!storage) {
            built.Error = "no gate by that id in this star";
            return built;
        }
        int loadAt = Position(StoredArtifacts.Read<game::List<Object *> *>(storage), load,
                              [](Object *stored) { return StoredItem.Read<Object *>(stored); });
        int unloadAt = Position(CarriedJobs(ship), unload, [](Object *item) { return item; });
        if ((load >= 0 && loadAt < 0) || (unload >= 0 && unloadAt < 0)) {
            built.Error = load >= 0 && loadAt < 0 ? "artifact " + std::to_string(load) + " is not in that gate"
                                                  : "artifact " + std::to_string(unload) + " is not aboard";
            return built;
        }
        built.Command = game::Handle(QSArtifactCommand.Get().CreateNewInstance());
        game::Run<void>(NewQSArtifactCommand, built.Command.Get(), loadAt, unloadAt, gate, ObjectId(ship));
        built.Note = std::string(load >= 0 ? "loading artifact " + std::to_string(load) : "") +
                     (load >= 0 && unload >= 0 ? " and " : "") +
                     (unload >= 0 ? "unloading artifact " + std::to_string(unload) : "") + " at gate " +
                     std::to_string(gate) + " with " + Name(ship, true);
    } else if (kind == "load") {
        Object *holder = StaticObject(system, Int(order, "holder", -1));
        int job = Int(order, "job", -1);
        if (!holder || job < 0) {
            built.Error = "no such shipment";
            return built;
        }
        built.Command = game::Handle(LoadJob.Get().CreateNewInstance());
        game::Run<void>(NewLoadJob, built.Command.Get(), ship, holder);
        LoadJobUids.Write(built.Command.Get(), NewIntList({job}));
        built.Note = "loading shipment " + std::to_string(job) + " at " + Name(holder) + " onto " + Name(ship, true);
    } else if (kind == "jump") {
        int64_t home = names::HomeSolarSystemId(player);
        bool fromHome = names::SolarSystemId.Read<int64_t>(system) == home;
        if (!fromHome && !qs_view::IsQuantumStar(system)) {
            built.Error = "a jump goes between the home star and the Quantum Star";
            return built;
        }
        int64_t target = fromHome ? LastQuantumStarId() : home;
        if (target == 0) {
            built.Error = "the corporation's Quantum Star is not known yet";
            return built;
        }
        Object *gate = StaticObject(system, DockedObjectId(ship));
        if (!gate) {
            built.Error = Name(ship, true) + " is not at a gate";
            return built;
        }
        game::List<Object *> *ships = game::NewList(objects::LogicCapitalShip);
        auto add = GenericList.Get().GetGeneric({objects::LogicCapitalShip.Get()}).GetMethod("Add", 1).cast<void>();
        game::Invoke([&] { add[(Object *)ships](ship); });
        built.Command = game::Handle(StargateCommand.Get().CreateNewInstance());
        game::Run<void>(NewStargate, built.Command.Get(), (Object *)ships, false, target, false, false, gate, !fromHome,
                        player);
        built.Note =
            "jumping " + Name(ship, true) + (fromHome ? " to the Quantum Star" : " home") + " from " + Name(gate);
    } else if (kind == "drone") {
        Object *carrier = shipment_drone::Carrier(system, names::PlayerId(player));
        if (carrier != ship) {
            built.Error = Name(ship, true) + " does not carry the shipment drone";
            return built;
        }
        if (shipment_drone::Live(system, names::PlayerId(player))) {
            built.Error = "the shipment drone is already out";
            return built;
        }
        Object *to = StaticObject(system, Int(order, "to", -1));
        if (!to) {
            built.Error = "no object by that id in this star";
            return built;
        }
        built.Command = shipment_drone::Launch(ship, to, player);
        if (!built.Command.Get()) {
            built.Error = "the shipment drone's paired modules are not unlocked";
            return built;
        }
        built.Note = "launching the shipment drone from " + Name(ship, true) + " to " + Name(to);
    } else if (kind == "rocket") {
        Object *module = HydroRocket(ship);
        if (!module) {
            built.Error = Name(ship, true) + " has no Miner rocket";
            return built;
        }
        int id = Int(order, "to", -1);
        Object *to = Ship(system, id);
        if (!to) to = StaticObject(system, id);
        if (!to) {
            built.Error = "no ship or object by that id in this star";
            return built;
        }
        built.Command = game::Handle(ActivateModule.Get().CreateNewInstance());
        game::Run<void>(NewActivateModule, built.Command.Get(), ship, module, to);
        built.Note = "firing the rocket of " + Name(ship, true) + " at " + Name(to, game::IsA(to, LogicCapitalShip));
    } else {
        built.Error = "the order is move, gate, load, jump, drone or rocket";
        return built;
    }
    // As the client does on sending (ClientApplication.SendClientCommand): stamped with the player, then checked
    // against the player, which some commands' checks for the star rely on (m_passedPlayerValidation).
    CommandPlayer.Write<int64_t>(built.Command.Get(), names::PlayerId(player));
    if (!IsValidForPlayer(built.Command.Get(), player)) {
        built.Error = "the game does not take it for the account now";
        built.Command = game::Handle();
        return built;
    }
    if (std::optional<std::string> refused = tap::RefusedClickedCommand(built.Command.Get())) {
        built.Error = *refused;
        built.Command = game::Handle();
    }
    return built;
}

Json Carry(const Json &order, std::chrono::milliseconds wait) {
    auto waiting = std::make_shared<Waiting>();
    waiting->order = order;
    std::unique_lock guard(lock);
    queue.push_back(waiting);
    if (!answered.wait_for(guard, wait, [&] { return waiting->done; })) {
        waiting->dropped = true;
        return {{"error", "the login under way did not carry it out in time"}};
    }
    return waiting->answer;
}

void Step(Object *app) {
    // Orders the client was given: answered once the tap passed the command, or when it never came.
    std::erase_if(sending, [](Sending &entry) {
        tap::ClickedState state = tap::ClickedOutcome(entry.command.Get());
        if (state == tap::ClickedState::Waiting) return false;
        if (state == tap::ClickedState::Sent) {
            log::Line("viewer: " + entry.note);
            Answer(entry.waiting, {{"note", entry.note}});
        } else {
            log::Line("viewer: not sent: " + entry.note);
            Answer(entry.waiting, {{"error", "the game's client did not send it"}});
        }
        return true;
    });
    std::deque<std::shared_ptr<Waiting>> taken;
    {
        std::lock_guard guard(lock);
        taken.swap(queue);
    }
    if (taken.empty()) return;
    Object *system = names::CurrentSolarSystem.Read<Object *>(app);
    Object *player = names::LocalPlayer.Read<Object *>(app);
    for (const auto &waiting : taken) {
        Json answer;
        if (waiting->dropped) continue;
        try {
            if (!system || !player) throw std::runtime_error("the game is in no star yet");
            Built built = Build(system, player, waiting->order);
            if (!built.Command.Get()) {
                answer = {{"error", built.Error}};
            } else {
                tap::AllowClicked(built.Command.Get());
                if (program::parts::SendCommand(app, built.Command.Get())) {
                    sending.push_back({waiting, std::move(built.Command), built.Note});
                    continue;
                }
                tap::ClickedOutcome(built.Command.Get());
                answer = {{"error", "the game's client would not send it"}};
            }
        } catch (const std::exception &error) {
            answer = {{"error", error.what()}};
        }
        Answer(waiting, answer);
    }
}

namespace {
// The live view's documents carry the controls (home_live, below this module, cannot call it itself).
[[maybe_unused]] const bool controlsGiven = (home_live::SetControlsSource(Controls), true);
}  // namespace

}  // namespace hades::pilot::orders
