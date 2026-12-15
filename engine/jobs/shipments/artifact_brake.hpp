// The level 1 artifacts as the scan counter's brake (watcher/ArtifactBrake.cs, the user's requests of 18 and 20
// November 2026). A planet holding an artifact, or with a moon holding one, makes no shipments, and its shipment timer
// then skips its roll, so parking a level 1 artifact on a planet before some of its timer's firings, and loading it
// again after the last, takes exactly those rolls out. The transport carrying most of them is the block ship: with
// several aboard it parks one on each of several planets at once. A running scan can only be made to end sooner, so
// when the counter would be ahead of the planned one at its finish, the scan job takes the surplus out this way.
//
// - Choose: one window shared by every park, from the park, which starts at once and is done within the lead, to the
//   pickup a minute after one of the parked planets' firings. A planet counts when none of its firings falls where
//   the park or the pickup route could still be under way, so its blocked firings are exactly those in between; of the
//   sets of such planets, one per artifact aboard, whose firings add up to the surplus, the one picked up soonest,
//   then the one with fewest artifacts.
// - Duty: carries a plan out with the game's commands, through ShipmentRun. Parks not done by ParkBy call the brake
//   off, and what was parked is loaded again.
#pragma once

#include "game.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"
#include "utc.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::artifact_brake {

// Room around a firing for the park before it and the pickup after it.
constexpr utc::Ticks AroundFiring = utc::Minutes(1);
// The pause between the block ship's orders when its rounds are flown on a copy of the star.
constexpr utc::Ticks FlightPause = utc::Seconds(1.5);

// The game's tick rate (LogicTime.TicksPerSecond).
int TicksPerSecond();

// One artifact parked on one planet, to take out that many of its firings.
struct Park {
    int PlanetId, ArtifactUid, Firings;
};

// StartBy: the latest the park round can start and still be done by ParkBy, as flown on a copy of the star.
struct Plan {
    int TransportId = 0;
    std::vector<Park> Parks;
    utc::Time ParkBy{}, PickupAt{}, StartBy{};
    int Firings() const;
};

// The ticks from now, up to `ticks`, at which the planet's shipment timer fires.
std::vector<int> Firings(game::Object *planet, int ticks);
// The block ship: the player's transport carrying the most level 1 artifacts; null with none aboard any.
game::Object *BlockShip(game::Object *system, int64_t playerId);
// `surplus` rolls to take out before a finish `finishTicks` from now; none when no set of planets allows it or no
// level 1 artifact is aboard a transport.
std::optional<Plan> Choose(game::Object *system, game::Object *player, int surplus, int finishTicks, utc::Time now);

// A round flown on a copy of the star with the game's own logic: ticks until its last artifact is unloaded or loaded,
// and the hydrogen its legs cost. None when the round has no route, fails, or takes over an hour.
struct Flight {
    int Ticks;
    int64_t FuelFP3;
};
std::optional<Flight> Fly(game::Object *copy, game::Object *player, const std::optional<shipment_plan::Result> &route);

// The block ship's round by way of holders: to each planet in turn, the nearest next, unloading its artifact there
// (park) or loading it. None when a planet cannot be reached.
std::optional<shipment_plan::Result> Route(game::Object *system, int64_t playerId, game::Object *ship,
                                           const std::vector<std::pair<game::Ref, int>> &visits, bool park);

// Carries a plan out: every artifact parked before ParkBy, and all loaded again from PickupAt. Done once they are all
// aboard again, with Failed saying why when the brake was given up.
class Duty {
public:
    Duty(Plan plan, ShipmentRun::Send send, ShipmentRun::Pause pause, ShipmentRun::Log log);

    bool Done() const { return done_; }
    const std::optional<std::string> &Failed() const { return failed_; }
    // An artifact went onto a planet or came off one since the last call, so a plan made before is out of date.
    bool Changed() const { return changed_; }

    void Step(game::Object *system, int64_t playerId, utc::Ticks now, utc::Time wallNow);

private:
    std::unique_ptr<ShipmentRun> Round(game::Object *system, int64_t playerId, game::Object *transport,
                                       const std::vector<std::pair<Park, game::Ref>> &visits, bool park,
                                       utc::Ticks now);
    void Give(const std::string &why);

    Plan plan_;
    ShipmentRun::Send send_;
    ShipmentRun::Pause pause_;
    ShipmentRun::Log log_;
    std::unique_ptr<ShipmentRun> run_;
    std::set<int> wasParked_;
    // From the pickup time, or once the park is called off: loading the parked artifacts again.
    bool collecting_ = false;
    std::optional<std::string> givenUp_;
    int rounds_ = 0;
    bool done_ = false;
    std::optional<std::string> failed_;
    bool changed_ = false;
};

}  // namespace hades::watcher::artifact_brake
