#include "messages.hpp"

namespace hades::pilot::messages {

const MessageClass RequestConnection{"LogicMessageRequestConnection"};
const MessageClass RequestConnectionResponse{"LogicMessageRequestConnectionResponse"};
const MessageClass KeepAlive{"LogicMessageKeepAlive"};
const MessageClass RequestCsv{"LogicMessageRequestCsv"};
const MessageClass ClientRequestsDisconnect{"LogicMessageClientRequestsDisconnect"};
const MessageClass RequestNewAccount{"LogicMessageRequestNewAccount"};
const MessageClass RequestLogin{"LogicMessageRequestLogin"};
const MessageClass TryLoginWithSocialInfo{"LogicMessageTryLoginWithSocialInfo"};
const MessageClass LoginResult{"LogicMessageLoginResult"};
const MessageClass ValidateClientTurn{"LogicMessageValidateClientTurn"};
const MessageClass LinkToDeviceWithCode{"LogicMessageLinkToDeviceWithCode"};
const MessageClass LinkToDeviceWithCodeNoExistingAccount{"LogicMessageLinkToDeviceWithCode_NoExistingAccount"};
const MessageClass FoundOtherBoundAccount{"LogicMessageFoundOtherBoundAccount"};
const MessageClass RequestNewLinkCode{"LogicMessageRequestNewLinkCode"};
const MessageClass NotifyClientOfLinkCode{"LogicMessageNotifyClientOfLinkCode"};
const MessageClass VisitSolarSystem{"LogicMessageVisitSolarSystem"};
const MessageClass AskForWhiteStarStatus{"LogicMessageAskForWhiteStarStatus"};
const MessageClass AskForAllianceInfo{"LogicMessageAskForAllianceInfo"};
const MessageClass AddCommand{"LogicMessageAddCommand"};
const MessageClass SolarSystemData{"LogicMessageSolarSystemData"};
const MessageClass FullPlayerUpdate{"LogicMessageFullPlayerUpdate"};
const MessageClass SocialLoginFailed{"LogicMessageSocialLoginFailed"};
const MessageClass DisconnectForReason{"LogicMessageDisconnectForReason"};

namespace {

const game::ClassName Message{"Logic", "Logic", "LogicMessage"};
const game::MethodName Package{Message, "Package", 1};
const game::MethodName GetMessageType{Message, "get_MessageType", 0};
const game::ClassName MessageGenerator{"Logic", "Logic", "LogicMessageGenerator"};
const game::MethodName CreateMessage{MessageGenerator, "createMessageFromType", 1};

}  // namespace

std::vector<uint8_t> Pack(game::Object *message) {
    return game::PackWith((uint16_t)TypeOf(message),
                          [&](game::Object *writer) { game::DirectVirtual<void>(message, Package, writer); });
}

int TypeOf(const std::vector<uint8_t> &plain) { return plain.size() >= 2 ? (int)(plain[0] | (plain[1] << 8)) : -1; }

int TypeOf(game::Object *message) { return game::CallVirtual<int>(message, GetMessageType); }

std::string NameOf(int type) {
    try {
        game::Object *made = game::Call([&] { return CreateMessage.As<game::Object *>()(type); });
        return made ? game::ShortClassOf(made) : "unknown";
    } catch (const game::GameException &) {
        return "unknown";
    }
}

}  // namespace hades::pilot::messages
