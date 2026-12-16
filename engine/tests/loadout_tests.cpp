// The Miner's saved loadouts (miner_loadout) and the mining job's use of them (mining::PlanMiningLoadouts,
// PlanRestoredLoadouts), on the scan 7 dry run's login: its Miner wears Mining Boost and Hydrogen Replicator, and
// Artifact Boost is unlocked. The account had no saved loadouts then, so each test saves the two it needs on the
// player, as the player would in the game.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "loadouts.hpp"
#include "mining.hpp"
#include "rules.hpp"

#include <filesystem>
#include <random>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace miner_loadout = hades::pilot::miner_loadout;
namespace mining = hades::pilot::mining;
using game::Object;
using Step = hades::pilot::miner_loadout::Step;

namespace {

constexpr int Tps = test::TicksPerSecond;

const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::MethodName DeliverBonus{LogicCapitalShip, "GetHydroDeliverBonus", 0};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName CooldownTimer{LogicModule, "ActivateCooldownTimer"};
const game::FieldName ActiveEffectTimer{LogicModule, "ActiveEffectTimer"};
const game::ClassName ShipDesign{"Logic", "Logic", "LogicShipDesign"};
const game::MethodName IsValidDesignForPlayer{ShipDesign, "IsValidDesignForPlayer", 1};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName Waypoint{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName FuelToNewWaypoint{Waypoint, "GetFuelCostFP3_FromEndOfRouteToNewWaypoint", 5};
const game::MethodName NewWaypoint{Waypoint, ".ctor", 3};
const game::FieldName PlayerIdField{pilot::names::LogicCommand, "m_playerId"};

// A new state folder, removed when the test ends (LoadoutTests.Dispose).
struct State {
    std::string folder;
    State() {
        auto path = std::filesystem::temp_directory_path() / ("loadout-state" + std::to_string(std::random_device{}()));
        std::filesystem::create_directories(path);
        folder = path.string();
    }
    ~State() { std::filesystem::remove_all(folder); }
};

Object *SlotZero(Object *ship) { return objects::SlotModules(ship).at(0); }

// GetCapitalShipData().Name.
std::string ShipTypeName(Object *ship) {
    static const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
    static const game::MethodName GetName{LogicData, "get_Name", 0};
    game::String *name = game::Run<game::String *>(GetName, objects::ShipData(ship));
    return name ? game::Text(name) : "";
}

}  // namespace

TEST_CASE("SavedLoadoutsAreFoundByNameAsTheGameComparesNamesAndForTheShipsTypeOnly") {
    auto saved = test::Saved();
    Object *player = saved.login.player;
    test::RemoveDesigns(player, [](Object *) { return true; });
    Object *transport = nullptr;
    for (Object *ship : test::Ships(saved.login.system)) {
        if (objects::Owner(ship) == test::PlayerId(player) && ShipTypeName(ship) == "Transport") {
            transport = ship;
            break;
        }
    }
    REQUIRE(transport);
    test::AddDesign(player, test::Design(transport, miner_loadout::Mining, {"TransportCapacity"}));
    CHECK(miner_loadout::Saved(player, saved.miner, miner_loadout::Mining) == nullptr);

    Object *spaced = test::Design(saved.miner, "  mining ", {"MiningBoost", "HydroReplicator"});
    test::AddDesign(player, spaced);
    CHECK(miner_loadout::Saved(player, saved.miner, miner_loadout::Mining) == spaced);
}

// Both loadouts are ones the game would put on the Miner: every module unlocked, and no more of a slot type than it
// has.
TEST_CASE("TheTestLoadoutsAreOnesTheGameAccepts") {
    auto saved = test::Saved();
    CHECK(game::Run<bool>(IsValidDesignForPlayer, saved.mining, saved.login.player));
    CHECK(game::Run<bool>(IsValidDesignForPlayer, saved.redStar, saved.login.player));
    CHECK(miner_loadout::CanChange(saved.miner));
}

TEST_CASE("AMinerInTheRedStarLoadoutGoesIntoTheMiningLoadoutBeforeWork") {
    auto saved = test::Saved();
    test::PutOn(saved.login, saved.miner, saved.redStar);
    auto choice = miner_loadout::BeforeWork(saved.login.player, saved.miner, false);
    CHECK(choice.step == Step::Wear);
    CHECK(choice.design == saved.mining);
}

TEST_CASE("AMinerAlreadyInTheMiningLoadoutIsLeftAlone") {
    auto saved = test::Saved();
    CHECK(miner_loadout::BeforeWork(saved.login.player, saved.miner, false).step == Step::None);
    CHECK(miner_loadout::BeforeWork(saved.login.player, saved.miner, true).step == Step::None);
}

// A fit that is neither loadout is the player's own doing: left alone, and a restore owed from before is dropped.
TEST_CASE("AFitThatIsNeitherLoadoutIsLeftAloneAndDropsARestoreOwed") {
    auto saved = test::Saved();
    test::PutOn(saved.login, saved.miner, test::Design(saved.miner, "Other", {"MiningBoost"}));
    CHECK(miner_loadout::BeforeWork(saved.login.player, saved.miner, false).step == Step::None);
    CHECK(miner_loadout::BeforeWork(saved.login.player, saved.miner, true).step == Step::Forget);
    CHECK(miner_loadout::AfterWork(saved.login.player, saved.miner, true).step == Step::Forget);
}

TEST_CASE("WithoutBothLoadoutsSavedNothingChanges") {
    auto saved = test::Saved();
    test::PutOn(saved.login, saved.miner, saved.redStar);
    test::RemoveDesigns(saved.login.player,
                        [](Object *design) { return test::DesignName(design) == miner_loadout::Mining; });
    auto choice = miner_loadout::BeforeWork(saved.login.player, saved.miner, false);
    CHECK(choice.step == Step::None);
    REQUIRE(choice.why);
    CHECK(choice.why->find(std::string("\"") + miner_loadout::Mining + "\"") != std::string::npos);
}

// Only a Miner the job put in the Mining loadout gets the Red Star loadout back.
TEST_CASE("AfterWorkRestoresOnlyWhatTheJobChanged") {
    auto saved = test::Saved();
    CHECK(miner_loadout::AfterWork(saved.login.player, saved.miner, false).step == Step::None);
    auto choice = miner_loadout::AfterWork(saved.login.player, saved.miner, true);
    CHECK(choice.step == Step::Restore);
    CHECK(choice.design == saved.redStar);

    test::PutOn(saved.login, saved.miner, saved.redStar);
    CHECK(miner_loadout::AfterWork(saved.login.player, saved.miner, true).step == Step::Forget);
}

TEST_CASE("ARestoreOwedWithNoRedStarLoadoutSavedIsDropped") {
    auto saved = test::Saved();
    test::RemoveDesigns(saved.login.player,
                        [](Object *design) { return test::DesignName(design) == miner_loadout::RedStar; });
    CHECK(miner_loadout::AfterWork(saved.login.player, saved.miner, true).step == Step::Forget);
}

TEST_CASE("RestoresOwedAreKeptInTheStateFolder") {
    State state;
    CHECK(miner_loadout::Owed(state.folder).empty());
    miner_loadout::SetOwed(state.folder, 17, true);
    miner_loadout::SetOwed(state.folder, 4, true);
    miner_loadout::SetOwed(state.folder, 17, true);
    CHECK(miner_loadout::Owed(state.folder) == std::set<int>{4, 17});
    miner_loadout::SetOwed(state.folder, 17, false);
    CHECK(miner_loadout::Owed(state.folder) == std::set<int>{4});
    miner_loadout::SetOwed(state.folder, 4, false);
    CHECK(miner_loadout::Owed(state.folder).empty());
    CHECK(!std::filesystem::exists(std::filesystem::path(state.folder) / miner_loadout::OwedFile));
}

// The swap the job relies on, in the game's own logic: the Red Star loadout takes Hydrogen Replicator's 6% off
// deliveries and the Mining loadout puts it back, and Mining Boost, in slot 0 in both, keeps its cooldown.
TEST_CASE("SwappingKeepsMiningBoostsCooldownAndMovesTheDeliveryBonus") {
    auto saved = test::Saved();
    Object *miner = saved.miner;
    CHECK(game::Run<int>(DeliverBonus, miner) == 6);
    CooldownTimer.Write<int>(SlotZero(miner), 600 * Tps);

    test::PutOn(saved.login, miner, saved.redStar);
    CHECK(game::Run<int>(DeliverBonus, miner) == 0);
    CHECK(test::ModuleName(SlotZero(miner)) == "MiningBoost");
    int cooldown = CooldownTimer.Read<int>(SlotZero(miner));
    CHECK(cooldown >= 590 * Tps);
    CHECK(cooldown <= 600 * Tps);

    test::PutOn(saved.login, miner, saved.mining);
    CHECK(game::Run<int>(DeliverBonus, miner) == 6);
    cooldown = CooldownTimer.Read<int>(SlotZero(miner));
    CHECK(cooldown >= 580 * Tps);
    CHECK(cooldown <= 600 * Tps);
}

TEST_CASE("TheJobPutsAProgrammedMinerInTheRedStarLoadoutIntoTheMiningLoadout") {
    State state;
    auto saved = test::Saved();
    test::PutOn(saved.login, saved.miner, saved.redStar);
    auto wear = mining::PlanMiningLoadouts(saved.login.system, saved.login.player, {saved.miner}, state.folder, false);
    REQUIRE(wear.size() == 1);
    CHECK(objects::ObjectId(wear[0].first) == objects::ObjectId(saved.miner));
    CHECK(wear[0].second == saved.mining);
    CHECK(mining::PlanMiningLoadouts(saved.login.system, saved.login.player, {}, state.folder, false).empty());
}

// A swap would end a running Mining Boost (the game removes the module), so a Miner boosting keeps its fit.
TEST_CASE("AMinerWhoseMiningBoostIsRunningKeepsItsFit") {
    State state;
    auto saved = test::Saved();
    test::PutOn(saved.login, saved.miner, saved.redStar);
    ActiveEffectTimer.Write<int>(SlotZero(saved.miner), 60 * Tps);
    CHECK(
        mining::PlanMiningLoadouts(saved.login.system, saved.login.player, {saved.miner}, state.folder, false).empty());
}

TEST_CASE("AFlyingMinerKeepsItsFitAndTheGameAgrees") {
    State state;
    auto saved = test::Saved();
    auto &login = saved.login;
    Object *miner = saved.miner;
    test::PutOn(login, miner, saved.redStar);
    Object *planet = nullptr;
    for (Object *item : test::StaticObjects(login.system)) {
        if (game::IsA(item, LogicPlanet) && objects::Owner(item) == test::PlayerId(login.player) &&
            objects::ObjectId(item) != objects::DockedObjectId(miner)) {
            planet = item;
            break;
        }
    }
    REQUIRE(planet);
    int fuel = 0;
    game::RunStatic<bool>(FuelToNewWaypoint, miner, planet, (uint8_t)0, &fuel, 0);
    game::Handle move(Waypoint.Get().CreateNewInstance());
    game::Run<void>(NewWaypoint, move.Get(), miner, planet, fuel);
    REQUIRE(test::Sender(login.system, login.player)(move.Get()));
    Object *travel = objects::TravelComponent(miner);
    test::Play(login.system, 30, [](double) {}, [&] { return objects::IsTravelling(travel); });
    CHECK((objects::IsTravelling(travel) || objects::IsPreparingToDepart(travel)));

    CHECK(!miner_loadout::CanChange(miner));
    CHECK(mining::PlanMiningLoadouts(login.system, login.player, {miner}, state.folder, false).empty());
    game::Handle refit(test::NewRefit(miner, saved.mining));
    PlayerIdField.Write<int64_t>(refit.Get(), test::PlayerId(login.player));
    CHECK(!objects::IsValidForSolarSystem(refit.Get(), login.system, test::PlayerId(login.player)));
}

TEST_CASE("TheJobRestoresAnOwedMinerAndDropsADebtAlreadyPaid") {
    State state;
    auto saved = test::Saved();
    auto &login = saved.login;
    CHECK(mining::PlanRestoredLoadouts(login.system, login.player, state.folder, false).empty());

    int minerId = objects::ObjectId(saved.miner);
    miner_loadout::SetOwed(state.folder, minerId, true);
    auto restores = mining::PlanRestoredLoadouts(login.system, login.player, state.folder, false);
    REQUIRE(restores.size() == 1);
    CHECK(restores[0].second == saved.redStar);

    test::PutOn(login, saved.miner, saved.redStar);
    CHECK(mining::PlanRestoredLoadouts(login.system, login.player, state.folder, true).empty());
    CHECK(miner_loadout::Owed(state.folder).count(minerId) == 1);
    CHECK(mining::PlanRestoredLoadouts(login.system, login.player, state.folder, false).empty());
    CHECK(miner_loadout::Owed(state.folder).count(minerId) == 0);
}
