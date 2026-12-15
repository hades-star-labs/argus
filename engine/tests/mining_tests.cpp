// The mining job's choices (mining::PlanMining, MiningBoosts, MorePrograms) on replayed logins
// (tooling/watcher-tests/MiningTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "mining.hpp"

#include <algorithm>
#include <set>
#include <tuple>

using namespace hades;
namespace objects = hades::watcher::objects;
namespace mining = hades::watcher::mining;
namespace home_star = hades::watcher::home_star;

namespace {

const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::FieldName HexGridField{watcher::names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName TicksToNextAsteroid{LogicSector, "m_ticksRemainingForNextAsteroidSpawn"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName HasCerberus{LogicSector, "HasCerberus", 0};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::MethodName HydrogenForPlayer{LogicAsteroidField, "HydroQuantityRemainingFP3ForPlayer", 1};
const game::MethodName SetIntegerHydrogenAmount{LogicAsteroidField, "SetIntegerHydrogenAmount", 1};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicYellowStarSectorData{"Logic", "Logic", "LogicYellowStarSectorData"};
const game::FieldName AsteroidsMax{LogicYellowStarSectorData, "AsteroidsMax"};
const game::FieldName HydrogenPerDay{LogicYellowStarSectorData, "HydrogenPerDay"};
const game::ClassName LogicMiningComponent{"Logic", "Logic", "LogicMiningComponent"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::MethodName HasMiningSpeedModifier{LogicModuleData, "HasMiningSpeedModifier", 0};
const game::MethodName GetTechManager{watcher::names::LogicHumanPlayer, "get_TechManager", 0};
const game::ClassName LogicTechManager{"Logic", "Logic", "LogicTechManager"};
const game::MethodName GetModuleBaseUnlockLevel{LogicTechManager, "GetModuleBaseUnlockLevel", 1};

const char *const Logins[] = {test::MineVisit, test::Scan6, test::Scan5};

game::Refs AllSectors(game::Object *system) {
    auto *sectors = GridSectors.Read<game::List<game::Object *> *>(HexGridField.Read<game::Object *>(system));
    game::Refs all;
    for (int i = 0; sectors && i < sectors->size; i++) {
        if (sectors->items->m_Items[i]) all.push_back(sectors->items->m_Items[i]);
    }
    return all;
}

game::Object *Data(game::Object *sector) {
    auto *rows = YellowStarSectors.Read<game::List<game::Object *> *>(objects::Tables());
    return rows->items->m_Items[test::SectorDataIndex(sector)];
}

int Number(game::Object *sector) { return home_star::Number(test::SectorQ(sector), test::SectorR(sector)); }

game::Refs Fields(game::Object *sector) {
    return objects::SortedValues(SortedAsteroidFields.Read<game::Object *>(sector));
}

int Missing(game::Object *sector) { return AsteroidsMax.Read<int>(Data(sector)) - (int)Fields(sector).size(); }

// The usable explored sectors with asteroids, as the planner takes them.
game::Refs AsteroidSectors(const test::Login &login) {
    game::Refs found;
    int64_t player = test::PlayerId(login.player);
    for (game::Object *sector : AllSectors(login.system)) {
        if (test::SectorQ(sector) == 0 && test::SectorR(sector) == 0) continue;
        if (game::Run<bool>(HasCerberus, sector) || !game::Run<bool>(IsVisibleByPlayer, sector, player)) continue;
        if (test::SectorDataIndex(sector) < 0 || AsteroidsMax.Read<int>(Data(sector)) <= 0) continue;
        found.push_back(sector);
    }
    return found;
}

int Hydrogen(game::Object *sector, int64_t playerId) {
    int total = 0;
    for (game::Object *field : Fields(sector)) total += game::Run<int>(HydrogenForPlayer, field, playerId);
    return total / objects::FuelFPUnit();
}

void Empty(const game::Refs &sectors) {
    for (game::Object *sector : sectors) {
        for (game::Object *field : Fields(sector)) game::Run<void>(SetIntegerHydrogenAmount, field, 0);
    }
}

bool GameAccepts(const test::Login &login, game::Object *miner, const game::Refs &sectors) {
    game::Handle command(test::NewMinerProgram(miner, sectors));
    return objects::IsValidForSolarSystem(command.Get(), login.system, test::PlayerId(login.player));
}

std::string Hexes(const game::Refs &sectors) {
    std::string text;
    for (game::Object *sector : sectors) text += (text.empty() ? "" : ", ") + std::to_string(Number(sector));
    return text;
}

}  // namespace

TEST_CASE("ProgramsAreValidAndTakeTheRichestUsableSectors") {
    for (const char *session : Logins) {
        CAPTURE(session);
        auto login = test::Load(session);
        for (const auto &[miner, sectors] : mining::PlanMining(login.system, login.player)) {
            CHECK(objects::Owner(miner) == test::PlayerId(login.player));
            for (game::Object *sector : sectors) {
                CHECK_MESSAGE(test::SectorDataIndex(sector) >= 0, "explored");
                CHECK_MESSAGE(!(test::SectorQ(sector) == 0 && test::SectorR(sector) == 0), "not the star's own hex");
            }
            CHECK(std::set<game::Object *>(sectors.begin(), sectors.end()).size() == sectors.size());
            CHECK_MESSAGE(GameAccepts(login, miner, sectors), "the game accepts the program " << Hexes(sectors));
        }
    }
}

TEST_CASE("OnlyIdleMinersGetAProgram") {
    for (const char *session : Logins) {
        CAPTURE(session);
        auto login = test::Load(session);
        for (const auto &order : mining::PlanMining(login.system, login.player)) {
            CHECK_MESSAGE(!mining::MinerBusy(order.first), "the Miner had nothing to do");
        }
    }
}

TEST_CASE("BoostsAreUnlockedMiningSpeedModulesOnOwnMiners") {
    for (const char *session : Logins) {
        CAPTURE(session);
        auto login = test::Load(session);
        game::Object *tech = game::Run<game::Object *>(GetTechManager, login.player);
        for (const auto &[miner, module] : mining::MiningBoosts(login.system, login.player, {})) {
            CHECK(objects::Owner(miner) == test::PlayerId(login.player));
            CHECK(test::Component(miner, LogicMiningComponent) != nullptr);
            game::Object *data = objects::ModuleData(module);
            CHECK(game::Run<bool>(HasMiningSpeedModifier, data));
            CHECK_MESSAGE(game::Run<int>(GetModuleBaseUnlockLevel, tech, objects::DataIndex(data)) >= 0,
                          "unlocked in the player's record");
        }
    }
}

// Mining visits leave the reserve sectors alone, to fill for a scan's speed-ups: the poorest in hydrogen a field, so
// they hold back the least.
TEST_CASE("VisitsLeaveTheReserveSectorsAlone") {
    for (const char *session : Logins) {
        CAPTURE(session);
        auto login = test::Load(session);
        auto reserved = mining::ReserveSectors(login.system, login.player, mining::DefaultReserve);
        CHECK(reserved.size() == (size_t)mining::DefaultReserve);
        auto perField = [](game::Object *sector) {
            return HydrogenPerDay.Read<int>(Data(sector)) / AsteroidsMax.Read<int>(Data(sector));
        };
        int most = 0;
        for (game::Object *sector : reserved) most = std::max(most, perField(sector));
        for (game::Object *sector : AsteroidSectors(login)) {
            if (std::find(reserved.begin(), reserved.end(), sector) != reserved.end()) continue;
            CHECK_MESSAGE(perField(sector) >= most, "hex " << Number(sector) << " holds " << perField(sector)
                                                           << " a field, under a reserve's " << most);
        }
        for (const auto &order : mining::PlanMining(login.system, login.player)) {
            for (game::Object *sector : order.second) {
                CHECK(std::find(reserved.begin(), reserved.end(), sector) == reserved.end());
            }
        }
    }
}

// For a scan's rolls the program starts where a mined field rolls soonest: of the sectors holding hydrogen, the fewest
// fields missing (a sector rolls at its next firings for those anyway), then the soonest firing.
TEST_CASE("ForRollsTheProgramStartsWhereAMinedFieldRollsSoonest") {
    auto login = test::Load(test::IdleMiner);
    int64_t player = test::PlayerId(login.player);
    auto orders = mining::PlanMining(login.system, login.player, true, true);
    REQUIRE(orders.size() == 1);
    game::Object *first = orders[0].second.at(0);
    CHECK_MESSAGE(Hydrogen(first, player) > 0, "the program starts in a sector holding hydrogen");
    auto key = [](game::Object *sector) { return std::make_tuple(Missing(sector), TicksToNextAsteroid.Read<int>(sector)); };
    for (game::Object *other : AsteroidSectors(login)) {
        if (Hydrogen(other, player) <= 0) continue;
        CHECK_MESSAGE(key(first) <= key(other), "hex " << Number(first) << " comes before hex " << Number(other));
    }
}

// A Miner stops by itself only once its program's sectors are bare; hydrogen still in them means it could not take it,
// so it is not programmed again.
TEST_CASE("AMinerThatStoppedWithHydrogenLeftInItsProgramGetsNoMore") {
    auto login = test::Load(test::MineVisit);
    auto done = mining::PlanMining(login.system, login.player);
    REQUIRE(!done.empty());
    CHECK(mining::MorePrograms(login.system, login.player, done).empty());
}

TEST_CASE("OnceItsProgramIsBareTheMinerGetsTheRichestSectorsLeft") {
    auto login = test::Load(test::MineVisit);
    auto done = mining::PlanMining(login.system, login.player);
    REQUIRE(!done.empty());
    game::Refs mined;
    for (const auto &order : done) mined.insert(mined.end(), order.second.begin(), order.second.end());
    Empty(mined);
    auto more = mining::MorePrograms(login.system, login.player, done);
    REQUIRE(more.size() == 1);
    auto [miner, next] = more[0];
    CHECK(objects::ObjectId(miner) == objects::ObjectId(done[0].first));
    REQUIRE(!next.empty());
    CHECK_MESSAGE(Hydrogen(next[0], test::PlayerId(login.player)) > 0, "the next program starts in a sector holding hydrogen");
    CHECK(std::find(mined.begin(), mined.end(), next[0]) == mined.end());
    CHECK_MESSAGE(GameAccepts(login, miner, next), "the game accepts the next program");
}

TEST_CASE("WithNoHydrogenLeftInAnyFieldThereIsNoMoreToDo") {
    auto login = test::Load(test::MineVisit);
    auto done = mining::PlanMining(login.system, login.player);
    Empty(AllSectors(login.system));
    CHECK(mining::MorePrograms(login.system, login.player, done).empty());
}
