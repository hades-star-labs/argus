#include "mining.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "log.hpp"
#include "pace.hpp"
#include "rules.hpp"
#include "shipment_run.hpp"

#include <algorithm>
#include <memory>

namespace hades::pilot::mining {

namespace {

using namespace objects;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::FieldName TicksToNextAsteroid{LogicSector, "m_ticksRemainingForNextAsteroidSpawn"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName HasCerberus{LogicSector, "HasCerberus", 0};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::MethodName HydrogenForPlayer{LogicAsteroidField, "HydroQuantityRemainingFP3ForPlayer", 1};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName TablesInstance{LogicDataTables, "Instance"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicYellowStarSectorData{"Logic", "Logic", "LogicYellowStarSectorData"};
const game::FieldName AsteroidsMax{LogicYellowStarSectorData, "AsteroidsMax"};
const game::FieldName HydrogenPerDay{LogicYellowStarSectorData, "HydrogenPerDay"};
const game::ClassName LogicMath{"Logic", "Logic", "LogicMath"};
const game::MethodName LenSquared{LogicMath, "LenSquared", 2};
const game::FieldName MiningSector{LogicMiningComponent, "m_miningSector"};
const game::FieldName LastAsteroidFieldId{LogicMiningComponent, "m_lastAsteroidFieldId"};
const game::FieldName CarriedHydrogenFP3{LogicMiningComponent, "CarriedHydrogenFP3"};
const game::FieldName AllowedMiningSectors{LogicMiningComponent, "AllowedMiningSectors"};
const game::FieldName WaitingForStorage{LogicMiningComponent, "m_waitingForHydrogenStatus"};
const game::MethodName GetIsMining{LogicMiningComponent, "get_IsMining", 0};
const game::MethodName TotalHydrogenCapacityFP3{LogicMiningComponent, "GetTotalHydroCapacityFP3", 0};
const game::MethodName MaxMiningSectors{LogicMiningComponent, "GetMaxMiningSectorsToClear", 0};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::MethodName MaxFuelStorageInt{LogicEconomyManager, "get_MaxFuelStorageInt", 0};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ActiveEffectTimer{LogicModule, "ActiveEffectTimer"};
const game::MethodName CanBeActivated{LogicModule, "CanBeActivated", 4};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName SlotType{LogicModuleData, "SlotType"};
const game::ClassName SlotTypes{LogicModuleData, "ModuleSlotType"};
const game::FieldName MiningSlot{SlotTypes, "Mining"};
const game::MethodName HasMiningSpeedModifier{LogicModuleData, "HasMiningSpeedModifier", 0};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetName{LogicData, "get_Name", 0};
const game::MethodName GetTechManager{names::LogicHumanPlayer, "get_TechManager", 0};
const game::ClassName LogicTechManager{"Logic", "Logic", "LogicTechManager"};
const game::MethodName GetModuleBaseUnlockLevel{LogicTechManager, "GetModuleBaseUnlockLevel", 1};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName SetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};
const game::MethodName NewSetMinerProgram{SetMinerProgram, ".ctor", 2};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::MethodName NewActivateModule{ActivateModule, ".ctor", 3};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::MethodName NewReplaceModules{ReplaceModules, ".ctor", 2};
const game::FieldName CommandPlayerId{names::LogicCommand, "m_playerId"};

constexpr utc::Ticks CheckEvery = utc::Minutes(2);
// The forecast's stand-in for BeforeOrder's pause of chance: its middle.
constexpr utc::Ticks ForecastPause = utc::Seconds((pace::BeforeOrder.Low + pace::BeforeOrder.High) / 2);

Object *Grid(Object *system) { return HexGrid.Read<Object *>(system); }

game::Refs AllSectors(Object *system) {
    auto *sectors = GridSectors.Read<game::List<Object *> *>(Grid(system));
    game::Refs all;
    for (int i = 0; sectors && i < sectors->size; i++) {
        if (sectors->items->m_Items[i]) all.push_back(sectors->items->m_Items[i]);
    }
    return all;
}

int HexNumber(Object *sector) { return home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector)); }

std::string Hex(Object *sector) { return sector ? "hex " + std::to_string(HexNumber(sector)) : "?"; }

Object *ClosestCell(Object *system, Vector2 position) {
    return game::Run<Object *>(GetClosestCell, Grid(system), position);
}

int64_t PlayerId(Object *player) { return game::Run<int64_t>(GetPlayerId, player); }

Object *Mining(Object *ship) { return Component(ship, LogicMiningComponent); }

bool IsMining(Object *mining) { return game::Run<bool>(GetIsMining, mining); }

int Hydrogen(Object *field, int64_t playerId) { return game::Run<int>(HydrogenForPlayer, field, playerId); }

game::Refs Fields(Object *sector) { return SortedValues(SortedAsteroidFields.Read<Object *>(sector)); }

int FieldCount(Object *sector) { return (int)Fields(sector).size(); }

// LogicVector2's subtraction, in wrapping int arithmetic as C# does it, then LogicMath.LenSquared.
int LengthSquared(Vector2 a, Vector2 b) {
    int x = (int)((uint32_t)a.x - (uint32_t)b.x), y = (int)((uint32_t)a.y - (uint32_t)b.y);
    return game::RunStatic<int>(LenSquared, x, y);
}

Object *SectorRow(Object *sector) {
    int index = SectorDataIndex.Read<int>(sector);
    auto *rows = YellowStarSectors.Read<game::List<Object *> *>(TablesInstance.Read<Object *>(nullptr));
    if (!rows || index < 0 || index >= rows->size) throw std::out_of_range("a sector's data index is out of range");
    return rows->items->m_Items[index];
}

// The player's Miners, in the star's order.
game::Refs Miners(Object *system, int64_t playerId) {
    game::Refs miners;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == playerId && Mining(ship)) miners.push_back(ship);
    }
    return miners;
}

game::Refs UsableSectors(Object *system, int64_t playerId) {
    game::Refs usable;
    for (Object *sector : AllSectors(system)) {
        if ((SectorQ.Read<int>(sector) != 0 || SectorR.Read<int>(sector) != 0) &&
            !game::Run<bool>(HasCerberus, sector) && game::Run<bool>(IsVisibleByPlayer, sector, playerId)) {
            usable.push_back(sector);
        }
    }
    return usable;
}

// Fields a sector can grow back before it is full, each a roll at one of its next firings.
int MissingFields(Object *sector) {
    if (SectorDataIndex.Read<int>(sector) < 0) return INT32_MAX;
    return AsteroidsMax.Read<int>(SectorRow(sector)) - FieldCount(sector);
}

bool HoldsHydrogen(Object *sector, int64_t playerId) {
    for (Object *field : Fields(sector)) {
        if (Hydrogen(field, playerId) >= FuelFPUnit()) return true;
    }
    return false;
}

// At work (MinerBusy), or docked at the player's own planet after unloading, waiting for the server's word on the
// storage to take up its program again (LogicMiningComponent.NotifyPlayerHydrogenStatus).
bool WillMine(Object *system, Object *miner) {
    if (MinerBusy(miner)) return true;
    if (!WaitingForStorage.Read<bool>(Mining(miner))) return false;
    Object *planet = StaticObject(system, DockedObjectId(miner));
    return planet && game::IsA(planet, LogicPlanet) && Owner(planet) == Owner(miner);
}

// An asteroid field PlanMining could program holds hydrogen for the player; checked first so a Miner left idle does
// not log the planner's lines every CheckEvery.
bool HydrogenToMine(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    for (Object *sector : UsableSectors(system, playerId)) {
        if (HoldsHydrogen(sector, playerId)) return true;
    }
    return false;
}

// The module's name (m_data.Name).
std::string ModuleName(Object *module) {
    auto *name = game::Run<game::String *>(GetName, ModuleData(module));
    return name ? game::Text(name) : "";
}

std::string Plural(int count, const char *one, const char *many) { return count == 1 ? one : many; }

}  // namespace

std::atomic<int> reserve{DefaultReserve};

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

game::Refs ReserveSectors(Object *system, Object *player, int count) {
    struct Entry {
        game::Ref sector;
        int perField, fields, number;
    };
    std::vector<Entry> entries;
    for (Object *sector : UsableSectors(system, PlayerId(player))) {
        if (SectorDataIndex.Read<int>(sector) < 0) continue;
        Object *row = SectorRow(sector);
        int most = AsteroidsMax.Read<int>(row);
        if (most <= 0) continue;
        entries.push_back({sector, HydrogenPerDay.Read<int>(row) / most, most, HexNumber(sector)});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.perField != b.perField) return a.perField < b.perField;
        if (a.fields != b.fields) return a.fields > b.fields;
        return a.number < b.number;
    });
    game::Refs reserved;
    for (size_t i = 0; i < entries.size() && (int)i < count; i++) reserved.push_back(entries[i].sector);
    return reserved;
}

std::vector<Order> PlanMining(Object *system, Object *player, bool whenFull, bool forRolls) {
    std::vector<Order> orders;
    int64_t playerId = PlayerId(player);
    game::Refs miners = Miners(system, playerId);
    Object *economy = Economy(player);
    game::Refs reserved = forRolls ? game::Refs{} : ReserveSectors(system, player, reserve.load());
    struct Entry {
        game::Ref sector;
        int hydrogen;
    };
    std::vector<Entry> sectors;
    int total = 0;
    for (Object *sector : UsableSectors(system, playerId)) {
        if (std::find(reserved.begin(), reserved.end(), sector) != reserved.end()) continue;
        int sum = 0;
        for (Object *field : Fields(sector)) sum += Hydrogen(field, playerId);
        sectors.push_back({sector, sum / FuelFPUnit()});
        total += sum / FuelFPUnit();
    }
    int fields = 0;
    for (Object *sector : AllSectors(system)) fields += FieldCount(sector);
    int stored = game::Run<int>(StoredFuelInt, economy), most = game::Run<int>(MaxFuelStorageInt, economy);
    std::string line = "hydrogen " + std::to_string(stored) + " of " + std::to_string(most) + "; " +
                       std::to_string(fields) + " asteroid" + Plural(fields, "", "s") + " holding " +
                       std::to_string(total) + " hydrogen";
    if (!reserved.empty()) {
        line += " outside hex" + Plural((int)reserved.size(), "", "es") + " ";
        for (size_t i = 0; i < reserved.size(); i++)
            line += (i ? " and " : "") + std::to_string(HexNumber(reserved[i]));
        line += ", kept for speed-ups";
    }
    line += "; " + std::to_string(miners.size()) + " Miner" + Plural((int)miners.size(), "", "s");
    log::Line(line);
    for (Object *miner : miners) {
        Object *mining = Mining(miner);
        Object *travel = TravelComponent(miner);
        log::Line(DescribeMiner(system, miner));
        if (IsMining(mining) || IsTravelling(travel) || IsPreparingToDepart(travel)) continue;
        if (game::Run<int>(StoredFuelInt, economy) >= game::Run<int>(MaxFuelStorageInt, economy) && !whenFull) {
            log::Line("the hydrogen storage is full, so the Miner stays");
            continue;
        }
        int count = game::Run<int>(MaxMiningSectors, mining);
        Vector2 at = Position(miner);
        struct Ranked {
            Entry entry;
            int missing, ticks, distance;
        };
        std::vector<Ranked> ranked;
        for (const Entry &entry : sectors) {
            ranked.push_back({entry, forRolls ? MissingFields(entry.sector) : 0,
                              forRolls ? TicksToNextAsteroid.Read<int>(entry.sector) : 0,
                              LengthSquared(game::Run<Vector2>(GetCenterPosition, entry.sector, Grid(system)), at)});
        }
        std::stable_sort(ranked.begin(), ranked.end(), [forRolls](const Ranked &a, const Ranked &b) {
            if (forRolls) {
                bool aHolds = a.entry.hydrogen > 0, bHolds = b.entry.hydrogen > 0;
                if (aHolds != bHolds) return aHolds;
                if (a.missing != b.missing) return a.missing < b.missing;
                if (a.ticks != b.ticks) return a.ticks < b.ticks;
            } else if (a.entry.hydrogen != b.entry.hydrogen) {
                return a.entry.hydrogen > b.entry.hydrogen;
            }
            return a.distance < b.distance;
        });
        game::Refs program;
        for (size_t i = 0; i < ranked.size() && (int)i < count; i++) program.push_back(ranked[i].entry.sector);
        int richest = 0;
        for (const Entry &entry : sectors) richest = std::max(richest, entry.hydrogen);
        if (sectors.empty() || richest <= 0) {
            log::Line("no asteroid holds hydrogen, so the Miner stays");
            continue;
        }
        if ((int)program.size() < count) {
            log::Line("the Miner's program takes " + std::to_string(count) + " sectors and only " +
                      std::to_string(program.size()) + " can be mined");
            continue;
        }
        orders.push_back({miner, program});
    }
    return orders;
}

std::vector<Order> MorePrograms(Object *system, Object *player, const std::vector<Order> &done) {
    int64_t playerId = PlayerId(player);
    game::Refs unfinished;
    for (const Order &order : done) {
        for (Object *sector : order.second) {
            if (HoldsHydrogen(sector, playerId) &&
                std::find(unfinished.begin(), unfinished.end(), sector) == unfinished.end()) {
                unfinished.push_back(sector);
            }
        }
    }
    if (!unfinished.empty()) {
        std::string hexes;
        for (size_t i = 0; i < unfinished.size(); i++) hexes += (i ? ", " : "") + Hex(unfinished[i]);
        log::Line("the Miner stopped with hydrogen left in " + hexes + ", so it gets no more programs this visit");
        return {};
    }
    log::Line("the Miner's program is done; planning another");
    return PlanMining(system, player);
}

std::vector<Pair> MiningBoosts(Object *system, Object *player, const std::set<int> &boosted) {
    std::vector<Pair> ready;
    int64_t playerId = PlayerId(player);
    int mining = MiningSlot.Constant<int>();
    Object *tech = game::Run<Object *>(GetTechManager, player);
    for (Object *miner : Miners(system, playerId)) {
        if (boosted.count(ObjectId(miner))) continue;
        for (Object *module : SlotModules(miner)) {
            if (!module) continue;
            Object *data = ModuleData(module);
            if (SlotType.Read<int>(data) != mining || !game::Run<bool>(HasMiningSpeedModifier, data) ||
                game::Run<int>(GetModuleBaseUnlockLevel, tech, DataIndex(data)) < 0) {
                continue;
            }
            game::String *error = nullptr, *parameter = nullptr;
            if (game::Run<bool>(CanBeActivated, module, &error, &parameter, -1, -1)) ready.push_back({miner, module});
        }
    }
    return ready;
}

std::vector<Pair> PlanMiningLoadouts(Object *system, Object *player, const game::Refs &programmed,
                                     const std::optional<std::string> &state, bool dryRun) {
    std::set<int> owed = state ? miner_loadout::Owed(*state) : std::set<int>{};
    game::Refs working;
    std::set<int> seen;
    auto add = [&](Object *ship) {
        if (seen.insert(ObjectId(ship)).second) working.push_back(ship);
    };
    for (Object *ship : programmed) add(ship);
    for (Object *ship : Miners(system, PlayerId(player))) {
        if (MinerBusy(ship)) add(ship);
    }
    std::vector<Pair> wear;
    for (Object *miner : working) {
        miner_loadout::Choice choice = miner_loadout::BeforeWork(player, miner, owed.count(ObjectId(miner)) > 0);
        std::string why = choice.why.value_or("");
        bool wearing = choice.step == miner_loadout::Step::Wear;
        if (wearing && !miner_loadout::CanChange(miner)) {
            log::Line(why + ", and is flying, so it keeps that loadout this visit");
            continue;
        }
        bool boosting = false;
        for (Object *module : SlotModules(miner)) boosting |= module && ActiveEffectTimer.Read<int>(module) > 0;
        if (wearing && boosting) {
            log::Line(why + ", and its Mining Boost is running, so it keeps that loadout this visit");
            continue;
        }
        log::Line(wearing ? why + "; it goes into the " + miner_loadout::Mining + " loadout first" : why);
        if (wearing) {
            wear.push_back({miner, choice.design});
        } else if (choice.step == miner_loadout::Step::Forget && !dryRun && state) {
            miner_loadout::SetOwed(*state, ObjectId(miner), false);
        }
    }
    return wear;
}

std::vector<Pair> PlanRestoredLoadouts(Object *system, Object *player, const std::string &state, bool dryRun) {
    std::set<int> owed = miner_loadout::Owed(state);
    std::vector<Pair> restores;
    for (Object *miner : Miners(system, PlayerId(player))) {
        miner_loadout::Choice choice = miner_loadout::AfterWork(player, miner, owed.count(ObjectId(miner)) > 0);
        std::string why = choice.why.value_or("");
        if (choice.step == miner_loadout::Step::Restore && !miner_loadout::CanChange(miner)) {
            log::Line(why + ", but the Miner is flying, so the " + miner_loadout::RedStar +
                      " loadout goes back on a later visit");
        } else if (choice.step == miner_loadout::Step::Restore) {
            log::Line(why + "; the " + miner_loadout::RedStar + " loadout goes back on the Miner");
            restores.push_back({miner, choice.design});
        } else if (choice.step == miner_loadout::Step::Forget) {
            log::Line(why);
            if (!dryRun) miner_loadout::SetOwed(state, ObjectId(miner), false);
        }
    }
    return restores;
}

std::string LoadoutSeen(const std::string &name) { return "the Miner in the " + name + " loadout within 30 s"; }

void ChangeLoadout(const Send &send, Object *system, Object *ship, Object *design, const std::string &name,
                   const std::optional<std::string> &state, bool dryRun, utc::Ticks now, Expectations &expected) {
    if (dryRun) {
        log::Line("would put the Miner in the " + name + " loadout (dry run)");
        return;
    }
    log::Line("putting the Miner in the " + name + " loadout");
    bool wearingMining = name == miner_loadout::Mining && state;
    if (wearingMining) miner_loadout::SetOwed(*state, ObjectId(ship), true);
    game::Handle command(ReplaceModules.Get().CreateNewInstance());
    game::Run<void>(NewReplaceModules, command.Get(), ship, design);
    if (!send(command.Get())) {
        log::Line("LOCAL: the client would not send the loadout");
        if (wearingMining) miner_loadout::SetOwed(*state, ObjectId(ship), false);
        return;
    }
    int minerId = ObjectId(ship);
    auto star = std::make_shared<game::Handle>(system);
    auto loadout = std::make_shared<game::Handle>(design);
    expected.push_back({now + utc::Seconds(30),
                        [star, loadout, minerId] {
                            Object *miner = Ship(star->Get(), minerId);
                            return miner && miner_loadout::Wears(miner, loadout->Get());
                        },
                        LoadoutSeen(name)});
}

MiningDuty::MiningDuty(Send send, std::optional<std::string> state)
    : MiningDuty(std::move(send), std::move(state), false) {}

MiningDuty::MiningDuty(Send send, std::optional<std::string> state, bool forecast)
    : send_(std::move(send)), state_(std::move(state)), forecast_(forecast) {}

MiningDuty MiningDuty::Forecast(Object *copy, Object *player, bool more) {
    MiningDuty duty(home_star::CopySender(copy, player), std::nullopt, true);
    duty.SetMore(more);
    return duty;
}

void MiningDuty::SetMore(bool value) {
    steered_ = true;
    if (value == more_) return;
    more_ = value;
    stopped_.clear();
    pauseFirst_ = true;
}

utc::Ticks MiningDuty::Pause() const { return forecast_ ? ForecastPause : pace::HumanPause(pace::BeforeOrder); }

void MiningDuty::Step(Object *system, Object *player, utc::Ticks now) {
    std::optional<log::Quiet> quiet;
    if (forecast_) quiet.emplace();
    for (size_t i = 0; i < expected_.size();) {
        if (expected_[i].Done()) {
            expected_.erase(expected_.begin() + i);
        } else if (now > expected_[i].By) {
            log::Line("LOCAL: no sign of " + expected_[i].What);
            expected_.erase(expected_.begin() + i);
        } else {
            i++;
        }
    }
    if (!forecast_ && !steered_) return;
    if (pauseFirst_) {
        pauseFirst_ = false;
        actAt_ = now + Pause();
    }
    if (now < actAt_) return;
    actAt_ = now + CheckEvery;
    Expectations dropped;
    Expectations &expected = forecast_ ? dropped : expected_;
    if (!more_) {
        Stop(system, player, now, expected);
        return;
    }
    if (!wear_.empty()) {
        auto [ship, design] = std::move(wear_.front());
        wear_.pop_front();
        ChangeLoadout(send_, system, ship.Get(), design.Get(), miner_loadout::Mining, state_, false, now, expected);
        actAt_ = now + Pause();
        return;
    }

    int64_t playerId = PlayerId(player);
    game::Refs miners = Miners(system, playerId);
    bool anyIdle = std::any_of(miners.begin(), miners.end(), [](Object *miner) { return !MinerBusy(miner); });
    std::vector<Order> orders =
        anyIdle && HydrogenToMine(system, player) ? PlanMining(system, player, true, true) : std::vector<Order>{};
    game::Refs unfitted;
    for (const Order &order : orders) {
        if (!fitted_.count(ObjectId(order.first))) unfitted.push_back(order.first);
    }
    for (Object *miner : miners) {
        if (MinerBusy(miner) && !fitted_.count(ObjectId(miner))) unfitted.push_back(miner);
    }
    if (!unfitted.empty()) {
        for (Object *miner : unfitted) fitted_.insert(ObjectId(miner));
        game::Refs programmed;
        for (const Order &order : orders) programmed.push_back(order.first);
        for (auto &[miner, design] : PlanMiningLoadouts(system, player, programmed, state_, false)) {
            wear_.emplace_back(game::Handle(miner), game::Handle(design));
        }
        if (!wear_.empty()) {
            actAt_ = now + Pause();
            return;
        }
    }

    if (!orders.empty()) {
        auto &[miner, sectors] = orders[0];
        std::string hexes;
        std::vector<int> program;
        for (size_t i = 0; i < sectors.size(); i++) {
            hexes += (i ? ", " : "") + Hex(sectors[i]);
            program.push_back(SectorQ.Read<int>(sectors[i]));
            program.push_back(SectorR.Read<int>(sectors[i]));
        }
        log::Line("speed-up: programming the Miner to mine " + hexes);
        game::Handle command(SetMinerProgram.Get().CreateNewInstance());
        game::Run<void>(NewSetMinerProgram, command.Get(), miner, NewIntList(program));
        if (!send_(command.Get())) {
            log::Line("LOCAL: the client would not send the program");
        } else {
            int minerId = ObjectId(miner);
            auto star = std::make_shared<game::Handle>(system);
            expected.push_back({now + utc::Seconds(60),
                                [star, minerId] {
                                    Object *ship = Ship(star->Get(), minerId);
                                    return ship && MinerBusy(ship);
                                },
                                "the Miner setting off on its program within 60 s"});
        }
        actAt_ = now + Pause();
        return;
    }

    for (auto &[miner, module] : MiningBoosts(system, player, {})) {
        if (!IsMining(Mining(miner))) continue;
        std::string name = ModuleName(module);
        log::Line("activating " + name + " on the Miner");
        game::Handle command(ActivateModule.Get().CreateNewInstance());
        game::Run<void>(NewActivateModule, command.Get(), miner, module, (Object *)nullptr);
        if (!send_(command.Get())) {
            log::Line("LOCAL: the client would not send " + name);
        } else {
            auto boost = std::make_shared<game::Handle>(module);
            expected.push_back({now + utc::Seconds(30),
                                [boost] { return ActiveEffectTimer.Read<int>(boost->Get()) > 0; },
                                name + " running within 30 s"});
        }
        actAt_ = now + Pause();
        return;
    }
}

// Sends one Miner that would go on mining (WillMine) to the nearest of the player's own buildings that the game lets
// it fly to, one a step. A Miner stops for good anywhere but at the player's own planet: only an arrival there
// delivers its hydrogen and takes up its program again, so it keeps what it carries. The move goes on the end of its
// route, so a Miner already flying passes its field or planet without mining there or resuming, and a Miner mining
// stops as it sets off.
void MiningDuty::Stop(Object *system, Object *player, utc::Ticks now, Expectations &expected) {
    int64_t playerId = PlayerId(player);
    game::Refs miners = Miners(system, playerId);
    // A Miner seen stopped is stopped again should it take up work.
    for (auto id = stopped_.begin(); id != stopped_.end();) {
        bool idle = std::any_of(miners.begin(), miners.end(),
                                [&](Object *ship) { return ObjectId(ship) == *id && !WillMine(system, ship); });
        id = idle ? stopped_.erase(id) : std::next(id);
    }
    Object *miner = nullptr;
    for (Object *ship : miners) {
        if (!stopped_.count(ObjectId(ship)) && WillMine(system, ship)) {
            miner = ship;
            break;
        }
    }
    if (!miner) return;
    stopped_.insert(ObjectId(miner));
    struct Near {
        game::Ref building;
        int distance;
    };
    std::vector<Near> buildings;
    for (Object *item : StaticObjects(system)) {
        if (game::IsA(item, LogicSpaceBuilding) && Owner(item) == playerId) {
            buildings.push_back({item, LengthSquared(Position(item), Position(miner))});
        }
    }
    std::stable_sort(buildings.begin(), buildings.end(),
                     [](const Near &a, const Near &b) { return a.distance < b.distance; });
    for (const Near &near : buildings) {
        Object *building = near.building;
        // The move as the game's client makes it, through the warp lanes when they make it shorter.
        std::optional<lane_route::Move> route = lane_route::For(miner, building);
        Object *move = route ? route->Command.Get() : nullptr;
        if (!move) continue;
        // The game's star check needs its player check first (m_passedPlayerValidation), as the client runs them.
        CommandPlayerId.Write<int64_t>(move, playerId);
        if (!IsValidForPlayer(move, player) || !IsValidForSolarSystem(move, system, playerId)) continue;
        std::string where = ShipmentRun::Describe(system, building);
        log::Line("speed-up: stopping the Miner at " + where);
        if (!send_(move)) {
            log::Line("LOCAL: the client would not send the Miner's move");
        } else {
            int minerId = ObjectId(miner), buildingId = ObjectId(building);
            auto star = std::make_shared<game::Handle>(system);
            expected.push_back({now + utc::Seconds(60),
                                [star, minerId, buildingId] {
                                    Object *ship = Ship(star->Get(), minerId);
                                    if (!ship) return false;
                                    if (DockedObjectId(ship) == buildingId) return true;
                                    auto *waypoints = Waypoints(ship);
                                    for (int i = 0; waypoints && i < waypoints->size; i++) {
                                        if (FinalWaypointObjectId(waypoints->items->m_Items[i]) == buildingId)
                                            return true;
                                    }
                                    return false;
                                },
                                "the Miner on its way to " + where + " within 60 s"});
        }
        actAt_ = now + Pause();
        return;
    }
    log::Line("the Miner has no building of the account's it can fly to, so it goes on mining");
}

}  // namespace hades::pilot::mining
