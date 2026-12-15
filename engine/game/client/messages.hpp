// The game's messages as the watcher handles them (tooling/capture/Wire.cs, Messages): their type numbers, read from
// each class's own TYPE constant at run time, and their bytes inside the encryption, a ushort type then the fields.
#pragma once

#include "game.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hades::watcher::messages {

namespace game = hades::game;

// A message class of the game's, in Logic, and its TYPE.
class MessageClass {
public:
    explicit MessageClass(const char *name) : class_("Logic", "Logic", name), type_(class_, "TYPE") {}
    const game::ClassName &Class() const { return class_; }
    int Type() const { return type_.Constant<int>(); }

private:
    game::ClassName class_;
    game::FieldName type_;
};

// The messages the watcher names.
extern const MessageClass RequestConnection, RequestConnectionResponse, KeepAlive, RequestCsv, ClientRequestsDisconnect,
    RequestNewAccount, RequestLogin, TryLoginWithSocialInfo, LoginResult, ValidateClientTurn, LinkToDeviceWithCode,
    LinkToDeviceWithCodeNoExistingAccount, FoundOtherBoundAccount, RequestNewLinkCode, NotifyClientOfLinkCode,
    VisitSolarSystem, AskForWhiteStarStatus, AskForAllianceInfo, AddCommand, SolarSystemData, FullPlayerUpdate, SocialLoginFailed,
    DisconnectForReason;

// A message's bytes, as the game's own Package writes them.
std::vector<uint8_t> Pack(game::Object *message);
// A message's type from its bytes, or -1 when there are too few.
int TypeOf(const std::vector<uint8_t> &plain);
// A message's type as its object gives it.
int TypeOf(game::Object *message);
// The name of the class the game makes for a type, or "unknown".
std::string NameOf(int type);

}  // namespace hades::watcher::messages
