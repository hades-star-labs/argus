// Carries out a shipment plan (shipment_plan) with the game's own commands, one leg at a time, each transport on its
// own (watcher/ShipmentRun.cs): fly to the next stop (LogicSetStaticObjectWaypointCommand, by the route and at the
// hydrogen cost the game's client gives that leg: lane_route), wait until it is docked there, which delivers what is
// aboard for it, then unload what the plan stages there (LogicUnloadJobFromFleetCommand) and load what it picks up
// (LogicLoadJobOnFleetCommand), with a pause of a person's length before each command. Every step's outcome is checked:
// a transport not docked at its stop in time, a shipment not delivered on arrival, a load or unload that did not
// happen, are LOCAL lines in the log, and that transport stops.
//
// The same code runs live, sending through the client, and offline on a copy of the star (the caller's send and
// pause).
#pragma once

#include "game.hpp"
#include "shipment_plan.hpp"
#include "utc.hpp"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace hades::watcher {

class ShipmentRun {
public:
    using Span = utc::Ticks;
    using Send = std::function<bool(game::Object *command)>;
    using Pause = std::function<Span()>;
    using Log = std::function<void(const std::string &line)>;

    ShipmentRun(shipment_plan::Result plan, Send send, Pause pause, Log log, Span now);

    bool Done() const;
    // Transports whose route ended early because what they came to pick up was gone, with nothing aboard and nothing
    // left to pick up further on.
    const std::set<int> &StoodDown() const { return stoodDown_; }

    void Step(game::Object *system, Span now);

    // The holder's name as a player reads it: the planet type or "moon", or the building, and its hex.
    static std::string Describe(game::Object *system, game::Object *item);

private:
    enum class Stage { Fly, Flying, Unload, Load, Done };

    struct Cursor {
        shipment_plan::Route Route;
        std::string Name;
        size_t Index = 0;
        Stage Phase = Stage::Fly;
        Span ActAt{}, WaitUntil{};
        // What the last command should have brought about: the shipment ids that should be aboard (true) or gone
        // (false), and what the command was, for the log.
        std::vector<std::pair<int, bool>> Expect;
        std::string Expecting;
        // When to skip the leg's wait to depart (LogicCommandFleetDepartNow), and whether that was sent.
        Span DepartAt{};
        bool DepartSent = false;
    };

    void StepOne(game::Object *system, Cursor &cursor, Span now);
    void Stop(Cursor &cursor, const std::string &why);

    shipment_plan::Result plan_;
    // The plan's holders, kept from the collector for as long as the run reads them.
    std::vector<game::Handle> kept_;
    Send send_;
    Pause pause_;
    Log log_;
    std::vector<Cursor> cursors_;
    std::set<int> stoodDown_;
};

}  // namespace hades::watcher
