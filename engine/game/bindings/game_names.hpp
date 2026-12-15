// Game names several parts of the watcher share, and small reads on them.
#pragma once

#include "game.hpp"

namespace hades::watcher::names {

namespace game = hades::game;

extern const game::ClassName ClientApplication;
extern const game::FieldName ApplicationInstance;  // ClientApplication.Instance
extern const game::FieldName CurrentSolarSystem;   // ClientApplication.CurrentSolarSystem
extern const game::FieldName LocalPlayer;          // ClientApplication.m_localPlayer
extern const game::ClassName LogicSolarSystem;
extern const game::FieldName SolarSystemId;  // LogicSolarSystem.SolarSystemID
extern const game::ClassName LogicPlayer;
extern const game::ClassName LogicHumanPlayer;
extern const game::ClassName LogicCommand;
extern const game::ClassName LogicCallbacks;
extern const game::FieldName CallbacksInstance;  // LogicCallbacks.Instance

int64_t PlayerId(game::Object *player);
int64_t HomeSolarSystemId(game::Object *player);
int CurrentSubtick(game::Object *system);

}  // namespace hades::watcher::names
