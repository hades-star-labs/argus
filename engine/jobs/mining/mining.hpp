// Mining the home star's asteroid fields: what the mining job (watcher/MineJob.cs) and the scan job's mining duty
// (watcher/MiningDuty.cs) choose, and the Miner as the home view words it (capture/HomeView.cs: MinerBusy,
// DescribeMiner).
//
// The game mines by itself once given a program (LogicMiningComponent): the Miner works through its program's sectors
// in order, takes its hold to the nearest planet when it is full or an asteroid field runs dry, and goes back, until
// the sectors are bare. Asteroid fields grow back one at a time in each explored sector
// (LogicSector.RefreshAsteroidSpawns, a day divided by the sector's AsteroidsMax apart).
#pragma once

#include "game.hpp"
#include "utc.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::mining {

using game::Object;

// What an order should bring about, by when, and the words for it when it does not.
struct Expectation {
    utc::Ticks By;
    std::function<bool()> Done;
    std::string What;
};
using Expectations = std::vector<Expectation>;
using Send = std::function<bool(Object *command)>;
using Order = std::pair<game::Ref, game::Refs>;  // a Miner and its program's sectors
using Pair = std::pair<game::Ref, game::Ref>;                // a Miner and a module or a loadout

// Mining, or on its way somewhere, so still working through its program.
bool MinerBusy(Object *miner);
// A Miner as a player would read it: where it is, what it is doing (mining a hex, on its way to one or to a planet,
// or waiting for orders), the hydrogen aboard against its hold, and its program.
std::string DescribeMiner(Object *system, Object *miner);
// The hex numbers of the Miner's program.
std::vector<int> ProgramHexes(Object *miner);

// How many asteroid sectors mining leaves alone to fill up, as reserves for a scan's speed-ups (ReserveSectors); the
// service's `reserve` setting. A full sector's regrowth timer fires without rolling, so a field mined from it rolls
// the counter at the sector's next firing, the soonest a mined field can.
constexpr int DefaultReserve = 2;
extern std::atomic<int> reserve;

// The `count` reserve sectors: of the usable explored sectors with asteroids, those with the least hydrogen a field
// (yellow_star_sectors HydrogenPerDay over AsteroidsMax), so they hold back the least; then the most fields, which
// grow back fastest and give the most rolls; then the lowest hex number. The sectors' data alone decides, so the
// same sectors stay reserved from visit to visit.
game::Refs ReserveSectors(Object *system, Object *player, int count);

// The programs a player would give now, with what each Miner is doing logged; the reserve sectors are left alone.
// whenFull: a program even with the hydrogen storage full, whose hydrogen over the cap is lost (a scan's mining duty,
// which needs the rolls). forRolls: for a scan's rolls rather than its hydrogen, reserves included: the sectors
// holding hydrogen with the fewest fields missing first, then the soonest firing, so each field mined adds a roll as
// soon as one can come.
std::vector<Order> PlanMining(Object *system, Object *player, bool whenFull = false, bool forRolls = false);

// Once the Miners have worked through `done`, the programs to give next (PlanMining), while asteroid fields still
// hold hydrogen. Hydrogen left in one of `done`'s sectors means the Miner could not take it, or a field grew back
// there since; either way no more programs this visit.
std::vector<Order> MorePrograms(Object *system, Object *player, const std::vector<Order> &done);

// The player's Miners with a mining speed module ready to activate (Mining Boost: in a Mining slot, speeding mining,
// unlocked in the player's record, and the game would activate it now), leaving out those already boosted.
std::vector<Pair> MiningBoosts(Object *system, Object *player, const std::set<int> &boosted);

// The Miners to put in the Mining loadout (miner_loadout::BeforeWork): those given a program and those already at
// work. One flying keeps its fit, and so does one whose Mining Boost is running. state: the folder of the owed
// restores, or none to treat none as owed and record nothing (a forecast).
std::vector<Pair> PlanMiningLoadouts(Object *system, Object *player, const game::Refs &programmed,
                                     const std::optional<std::string> &state, bool dryRun);

// The Miners owed the Red Star loadout (miner_loadout::AfterWork) that can take it now. One flying keeps the debt.
std::vector<Pair> PlanRestoredLoadouts(Object *system, Object *player, const std::string &state, bool dryRun);

// Puts a saved loadout on a Miner, as the game's ship screen does. Putting on the Mining loadout makes the Red Star
// loadout owed before the command goes, so a visit that ends before the server answers still leaves it owed.
void ChangeLoadout(const Send &send, Object *system, Object *ship, Object *design, const std::string &name,
                   const std::optional<std::string> &state, bool dryRun, utc::Ticks now, Expectations &expected);
std::string LoadoutSeen(const std::string &name);

// Keeping the account's Miners at work through a scan (the scan job's --mining yes), stepped from the scan job's
// loop. While More: a Miner about to work goes into the Mining loadout first, once per duty; an idle Miner gets a
// program while an asteroid field holds hydrogen it can take (PlanMining for the rolls, the storage full or not); a
// mining Miner's Mining Boost goes on whenever the game would activate it. Once More is false, each Miner that would
// go on mining is stopped, and none gets a program until More is true again. It looks every CheckEvery and pauses
// after each order, and before the first order after More changes. The live duty orders nothing until More has been
// set from the scan job's first plan. As a forecast on a copy of the star, its commands go to the copy, it records
// no owed restore, logs nothing, and pauses ForecastPause after each order.
class MiningDuty {
public:
    // state: the folder the owed restores are kept in.
    MiningDuty(Send send, std::optional<std::string> state);
    static MiningDuty Forecast(Object *copy, Object *player, bool more = true);

    bool More() const { return more_; }
    void SetMore(bool value);
    void Step(Object *system, Object *player, utc::Ticks now);

private:
    MiningDuty(Send send, std::optional<std::string> state, bool forecast);
    void Stop(Object *system, Object *player, utc::Ticks now, Expectations &expected);
    utc::Ticks Pause() const;

    Send send_;
    std::optional<std::string> state_;
    bool forecast_;
    // Miners whose loadout has been seen to, so each is put in the Mining loadout at most once.
    std::set<int> fitted_;
    std::deque<std::pair<game::Handle, game::Handle>> wear_;
    Expectations expected_;
    // Miners sent to stop since More last went false.
    std::set<int> stopped_;
    utc::Ticks actAt_{};
    bool more_ = true;
    bool pauseFirst_ = false;
    // More has been set, so the live duty may order.
    bool steered_ = false;
};

}  // namespace hades::watcher::mining
