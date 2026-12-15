#include "game_names.hpp"

namespace hades::watcher::names {

const game::ClassName ClientApplication{"client_lib", "client_lib", "ClientApplication"};
const game::FieldName ApplicationInstance{ClientApplication, "Instance"};
const game::FieldName CurrentSolarSystem{ClientApplication, "CurrentSolarSystem"};
const game::FieldName LocalPlayer{ClientApplication, "m_localPlayer"};
const game::ClassName LogicSolarSystem{"Logic", "Logic", "LogicSolarSystem"};
const game::FieldName SolarSystemId{LogicSolarSystem, "SolarSystemID"};
const game::ClassName LogicPlayer{"Logic", "Logic", "LogicPlayer"};
const game::ClassName LogicHumanPlayer{"Logic", "Logic", "LogicHumanPlayer"};
const game::ClassName LogicCommand{"Logic", "Logic", "LogicCommand"};
const game::ClassName LogicCallbacks{"Logic", "Logic", "LogicCallbacks"};
const game::FieldName CallbacksInstance{LogicCallbacks, "Instance"};

namespace {
const game::MethodName PlayerGetId{LogicPlayer, "get_Id", 0};
const game::FieldName HomeSolarSystem{LogicPlayer, "HomeSolarSystemId"};
const game::MethodName GetCurrentSubtick{LogicSolarSystem, "get_CurrentSubtick", 0};
}  // namespace

int64_t PlayerId(game::Object *player) {
    return game::Call([&] { return PlayerGetId.As<int64_t>()[player](); });
}

int64_t HomeSolarSystemId(game::Object *player) { return HomeSolarSystem.Read<int64_t>(player); }

int CurrentSubtick(game::Object *system) {
    return game::Call([&] { return GetCurrentSubtick.As<int>()[system](); });
}

}  // namespace hades::watcher::names
