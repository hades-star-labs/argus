#include "shipment_run.hpp"

#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "rules.hpp"

#include <algorithm>

namespace hades::pilot {

namespace {

using namespace objects;
using game::Object;

constexpr ShipmentRun::Span ArriveWait = utc::Seconds(180);
constexpr ShipmentRun::Span ActionWait = utc::Seconds(45);

const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::MethodName NewLoadJob{LoadJob, ".ctor", 2};
const game::FieldName LoadJobUids{LoadJob, "m_jobUids"};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::MethodName NewUnloadJob{UnloadJob, ".ctor", 2};
const game::FieldName UnloadJobUids{UnloadJob, "m_jobUids"};
const game::ClassName DepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};
const game::MethodName NewDepartNow{DepartNow, ".ctor", 1};

game::Refs Carried(Object *ship) {
    auto *jobs = CarriedJobs(ship);
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

std::string Joined(const std::vector<int> &ids) {
    std::string text;
    for (int id : ids) text += (text.empty() ? "" : ", ") + std::to_string(id);
    return text;
}

// A command made by its two-object constructor, with its job ids set, as the C# object initializer does.
game::Handle JobCommand(const game::ClassName &type, const game::MethodName &constructor, const game::FieldName &uids,
                        Object *ship, Object *holder, const std::vector<int> &ids) {
    game::Handle command(type.Get().CreateNewInstance());
    game::Run<void>(constructor, command.Get(), ship, holder);
    uids.Write(command.Get(), NewIntList(ids));
    return command;
}

}  // namespace

ShipmentRun::ShipmentRun(shipment_plan::Result plan, Send send, Pause pause, Log log, Span now)
    : plan_(std::move(plan)), send_(std::move(send)), pause_(std::move(pause)), log_(std::move(log)) {
    for (Object *node : plan_.Nodes) kept_.emplace_back(node);
    int number = 1;
    for (const shipment_plan::Route &route : plan_.Routes) {
        Cursor cursor;
        cursor.Route = route;
        cursor.Name = "transport " + std::to_string(number++);
        cursor.ActAt = now + pause_();
        cursors_.push_back(cursor);
    }
}

bool ShipmentRun::Done() const {
    return std::all_of(cursors_.begin(), cursors_.end(), [](const Cursor &c) { return c.Phase == Stage::Done; });
}

void ShipmentRun::Step(Object *system, Span now) {
    for (Cursor &cursor : cursors_) {
        if (cursor.Phase != Stage::Done) StepOne(system, cursor, now);
    }
}

std::string ShipmentRun::Describe(Object *system, Object *item) {
    static const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
    std::string kind = game::IsA(item, LogicPlanet) ? DataName(item).value_or("")
                       : IsMoon(item)               ? "moon"
                                                    : DataName(item).value_or(TypeName(item));
    return kind + " in hex " + std::to_string(HexAt(system, Position(item)));
}

void ShipmentRun::StepOne(Object *system, Cursor &cursor, Span now) {
    Object *ship = objects::Ship(system, cursor.Route.TransportId);
    if (!ship) {
        Stop(cursor, "LOCAL: " + cursor.Name + " is no longer in the star");
        return;
    }
    std::set<int> aboard;
    for (Object *job : Carried(ship)) aboard.insert(ShipmentUid(job));
    // The last command's effect, checked before anything else is done, the end of the route included: a caller that
    // sees the run done acts on a star that already shows it.
    if (!cursor.Expect.empty()) {
        if (std::all_of(cursor.Expect.begin(), cursor.Expect.end(),
                        [&](auto &entry) { return (aboard.count(entry.first) > 0) == entry.second; })) {
            cursor.Expect.clear();
        } else if (now > cursor.WaitUntil) {
            Stop(cursor, "LOCAL: " + cursor.Name + "'s " + cursor.Expecting + " did not happen within " +
                             dotnet::Format(std::chrono::duration<double>(ActionWait).count(), 15, true) + " s");
            return;
        } else {
            return;
        }
    }
    if (cursor.Index >= cursor.Route.Stops.size()) {
        cursor.Phase = Stage::Done;
        log_(cursor.Name + " has finished its run");
        return;
    }
    const shipment_plan::Stop &stop = cursor.Route.Stops[cursor.Index];
    Object *holder = plan_.Nodes.at(stop.Node);
    Object *live = StaticObject(system, ObjectId(holder));
    if (!live) {
        Stop(cursor, "LOCAL: the stop " + std::to_string(ObjectId(holder)) + " is gone");
        return;
    }
    holder = live;
    int holderId = ObjectId(holder);
    if (now < cursor.ActAt) return;
    Object *travel = TravelComponent(ship);
    auto needTravel = [&] {
        if (!travel) throw std::invalid_argument("a transport has no travel component");
        return travel;
    };
    switch (cursor.Phase) {
        case Stage::Fly: {
            if (DockedObjectId(ship) == holderId) {
                cursor.Phase = Stage::Unload;
                return;
            }
            auto move = lane_route::For(ship, holder);
            if (!move) {
                Stop(cursor, "LOCAL: no leg for " + cursor.Name + " to " + Describe(system, holder));
                return;
            }
            std::vector<int> bound;
            for (Object *job : Carried(ship)) {
                if (Destination(job) == holderId) bound.push_back(ShipmentUid(job));
            }
            auto lanes = lane_route::Describe(system, move->Path);
            log_("sending " + cursor.Name + " to " + Describe(system, holder) + " for " +
                 dotnet::Format(move->FuelFP3 / (double)FuelFPUnit(), 1, true) + " hydrogen" +
                 (lanes ? " through " + *lanes : "") + (bound.empty() ? "" : ", delivering " + Joined(bound)));
            if (!send_(move->Command.Get())) {
                Stop(cursor, "LOCAL: the client would not send " + cursor.Name + " to " + Describe(system, holder));
                return;
            }
            cursor.Phase = Stage::Flying;
            cursor.WaitUntil = now + ArriveWait;
            cursor.DepartAt = now + pause_();
            cursor.DepartSent = false;
            return;
        }
        case Stage::Flying: {
            // A ship given a waypoint waits FleetDepartTimeInSeconds (9 in a home star) before it sets off, as the
            // game's Depart Now button skips (ShipMoveHelper2.DepartNow).
            if (!cursor.DepartSent && IsPreparingToDepart(needTravel()) && now >= cursor.DepartAt) {
                cursor.DepartSent = true;
                game::Handle depart(DepartNow.Get().CreateNewInstance());
                game::Run<void>(NewDepartNow, depart.Get(), ship);
                if (!send_(depart.Get())) log_("LOCAL: the client would not send " + cursor.Name + "'s depart now");
                return;
            }
            auto route = [&] {
                auto *waypoints = Waypoints(ship);
                if (!waypoints) throw std::invalid_argument("a transport's travel has no list of waypoints");
                return waypoints->size;
            };
            if (DockedObjectId(ship) == holderId && !IsTravelling(needTravel()) && !IsPreparingToDepart(travel) &&
                route() == 0) {
                // An artifact is handed over only while the research station has a free slot (ShipmentDuty checks).
                std::vector<int> undelivered;
                for (Object *job : Carried(ship)) {
                    if (!Artifact(job) && Destination(job) == holderId) undelivered.push_back(ShipmentUid(job));
                }
                if (!undelivered.empty()) {
                    log_("LOCAL: " + cursor.Name + " reached " + Describe(system, holder) + " and still holds " +
                         Joined(undelivered) + " for it");
                }
                cursor.Phase = Stage::Unload;
                cursor.ActAt = now + pause_();
            } else if (now > cursor.WaitUntil) {
                Stop(cursor, "LOCAL: " + cursor.Name + " did not reach " + Describe(system, holder) + " within " +
                                 dotnet::Format(std::chrono::duration<double>(ArriveWait).count(), 15, true) + " s");
            }
            return;
        }
        case Stage::Unload: {
            cursor.Phase = Stage::Load;
            std::vector<int> unload;
            for (int uid : stop.Unload) {
                if (aboard.count(uid)) unload.push_back(uid);
            }
            if (unload.empty()) return;
            log_(cursor.Name + " unloading " + Joined(unload) + " at " + Describe(system, holder) + " for a later run");
            game::Handle command = JobCommand(UnloadJob, NewUnloadJob, UnloadJobUids, ship, holder, unload);
            if (!send_(command.Get())) {
                Stop(cursor, "LOCAL: the client would not send " + cursor.Name + "'s unload");
                return;
            }
            cursor.Expect.clear();
            for (int uid : unload) cursor.Expect.push_back({uid, false});
            cursor.Expecting = "unload at " + Describe(system, holder);
            cursor.WaitUntil = now + ActionWait;
            cursor.ActAt = now + pause_();
            return;
        }
        case Stage::Load: {
            std::set<int> waiting;
            auto *jobs = TradeJobs(holder);
            if (!jobs) throw std::invalid_argument("a holder has no list of shipments");
            for (int i = 0; i < jobs->size; i++) waiting.insert(ShipmentUid(jobs->items->m_Items[i]));
            std::vector<int> load;
            for (int uid : stop.Load) {
                if (waiting.count(uid)) load.push_back(uid);
            }
            if (load.size() < stop.Load.size()) {
                log_("LOCAL: " + std::to_string(stop.Load.size() - load.size()) + " of the shipments planned at " +
                     Describe(system, holder) + " are gone");
                bool nothingLater = std::all_of(cursor.Route.Stops.begin() + cursor.Index + 1, cursor.Route.Stops.end(),
                                                [](const shipment_plan::Stop &next) { return next.Load.empty(); });
                if (load.empty() && CarriedJobs(ship)->size == 0 && nothingLater) {
                    stoodDown_.insert(cursor.Route.TransportId);
                    Stop(cursor, cursor.Name + " stands down at " + Describe(system, holder) +
                                     ": nothing is aboard and nothing is left to pick up");
                    return;
                }
            }
            cursor.Index++;
            cursor.Phase = Stage::Fly;
            cursor.ActAt = now + pause_();
            if (load.empty()) return;
            log_(cursor.Name + " loading " + Joined(load) + " at " + Describe(system, holder));
            game::Handle command = JobCommand(LoadJob, NewLoadJob, LoadJobUids, ship, holder, load);
            if (!send_(command.Get())) {
                Stop(cursor, "LOCAL: the client would not send " + cursor.Name + "'s load");
                return;
            }
            cursor.Expect.clear();
            for (int uid : load) cursor.Expect.push_back({uid, true});
            cursor.Expecting = "load at " + Describe(system, holder);
            cursor.WaitUntil = now + ActionWait;
            return;
        }
        case Stage::Done:
            return;
    }
}

void ShipmentRun::Stop(Cursor &cursor, const std::string &why) {
    log_(why);
    cursor.Phase = Stage::Done;
}

}  // namespace hades::pilot
