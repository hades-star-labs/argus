#include "lanes.hpp"

#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "rules.hpp"

#include <doctest.h>

#include <algorithm>

namespace hades::test {

namespace objects = pilot::objects;
namespace warp_lanes = pilot::warp_lanes;

namespace {
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName ActivationHours{LogicGlobals, "WarpLaneActivationTimeHrs"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::MethodName SpaceBuildingByName{LogicDataTables, "GetSpaceBuildingByName", 1};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::MethodName NewBuilding{LogicSpaceBuilding, ".ctor", 2};
const game::MethodName StartConstruction{LogicSpaceBuilding, "StartConstructionOrUpgradeToNextLevel", 0};
const game::MethodName FinishConstructionNow{LogicSpaceBuilding, "FinishConstructionNow", 0};
const game::ClassName LogicGameObject{"Logic", "Logic", "LogicGameObject"};
const game::MethodName SetPosition{LogicGameObject, "SetPosition", 1};
const game::FieldName Owner{LogicGameObject, "OwnerPlayerId"};
const game::MethodName AddStaticObject{pilot::names::LogicSolarSystem, "AddStaticObject", 2};
const game::ClassName LinkHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};
const game::MethodName NewLinkHubs{LinkHubs, ".ctor", 2};
const game::ClassName LogicWarpLaneComponent{"Logic", "Logic", "LogicWarpLaneComponent"};
const game::MethodName LaneFastForward{LogicWarpLaneComponent, "FastForwardTime", 1};
}  // namespace

int LaneActiveSeconds() { return ActivationHours.Read<int>(objects::Globals()) * 3600; }

game::Object *SectorOfHex(game::Object *system, int hex) {
    auto [q, r] = Hex(hex);
    return Sector(system, q, r);
}

game::Object *Hub(game::Object *system, int64_t playerId, int hex) {
    game::Object *data =
        game::Run<game::Object *>(SpaceBuildingByName, objects::Tables(), game::NewString("WarpLaneHub"));
    game::Object *hub = LogicSpaceBuilding.Get().CreateNewInstance();
    game::Run<void>(NewBuilding, hub, data, true);
    game::Run<void>(SetPosition, hub, Centre(system, SectorOfHex(system, hex)));
    Owner.Write<int64_t>(hub, playerId);
    game::Run<void>(AddStaticObject, system, hub, false);
    game::Run<void>(StartConstruction, hub);
    game::Run<void>(FinishConstructionNow, hub);
    return hub;
}

game::Object *NewLink(game::Object *hub, game::Object *other) {
    game::Object *command = LinkHubs.Get().CreateNewInstance();
    game::Run<void>(NewLinkHubs, command, hub, other);
    return command;
}

std::pair<game::Ref, game::Ref> Build(const Login &login, int fromHex, int toHex) {
    int64_t player = PlayerId(login.player);
    game::Object *hub = Hub(login.system, player, fromHex);
    game::Object *other = Hub(login.system, player, toHex);
    int hydrogen = (int)(objects::StoredHydrogenFP3(login.player) / objects::FuelFPUnit());
    SetHydrogen(login.player, std::max(hydrogen, 5000));
    game::Handle link(NewLink(hub, other));
    REQUIRE(Sender(login.system, login.player)(link.Get()));
    Tick(login.system, 2);
    SetHydrogen(login.player, hydrogen);
    REQUIRE(warp_lanes::IsActive(warp_lanes::Lane(hub)));
    return {hub, other};
}

LaneStar Lane() {
    Login login = Load(MineVisit);
    auto [hub, other] = Build(login, 1, 2);
    return {login, hub, other};
}

void Lapse(game::Object *system, game::Object *hub, game::Object *other) {
    for (game::Object *end : {hub, other}) {
        game::CallVirtual<void>(warp_lanes::Lane(end), LaneFastForward, LaneActiveSeconds());
    }
    REQUIRE(warp_lanes::Lapsed(system, objects::Owner(hub)).size() == 1);
}

}  // namespace hades::test
