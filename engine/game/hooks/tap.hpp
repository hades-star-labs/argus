// Hooks on the game's own network code that let the pilot decide what its client sends and receives:
// - Every message the client sends goes through TcpConnection.SendMessage. One whose type is not in the allow list is
//   dropped there, so nothing the client sends can change the game, whichever code asks to send it. The exceptions are
//   the jobs that act in the account's own home star: a game command (LogicMessageAddCommand) passes when its class is
//   in HomeStarCommandTypes, which the job sets, the client is in its own home star, and the command passes that
//   command's own checks (RefusedHomeStarCommand). The other is a command the user clicked for in the viewer
//   (AllowClicked): checked when the order is made (RefusedClickedCommand: a move, a Quantum Star gate's load or
//   unload, or a shipment's load, for one of the account's own ships, which the game takes), one send of a command of
//   that class for that ship then passes, in whichever star the client is.
// - Every message it receives is decrypted by LogicSymmetricalEncryption.Decrypt, whose only caller is TcpConnection.
// - Both directions go to the current Session. A message whose type Session withholds is listed but not written, and
//   one holding the account's password is not recorded at all.
// - ClientApplication.TryNextServerIfPossible, which moves a client the live server turns away to the game's staging
//   and development servers, ends the connection with the server's result code instead.
#pragma once

#include <chrono>

#include "game.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace hades::pilot::tap {

namespace game = hades::game;

// Making the spare account or logging in to it, the checksum the client owes the server every turn, and the link code.
std::set<int> LinkTypes();
// The login, the checksum the client owes the server every turn, opening a star, and asking for the corporation's
// star status (which holds the Quantum Star's ID).
std::set<int> WatchTypes();
// The watch's, and asking for the corporation's member list (the members' Red Star levels): the Quantum Star watch.
std::set<int> QuantumWatchTypes();
// The message types allowed now.
std::set<int> Allowed();

// Game commands by their class's name in Logic. Each list is checked against the game at start.
using Commands = std::vector<std::string>;
extern const Commands ScanCommands;
// A shipment run: the account's own transports flown between its own holders of shipments, loading and unloading,
// each leg started at once with Depart Now; the Shipment Drone launched; and a transport put in its saved Shipment
// Drone loadout when none carries the drone, or in its saved Shipments loadout for an artifact too big for any empty
// transport's hold.
extern const Commands ShipmentCommands;
extern const Commands ResearchCommands;
// A warp lane of the account's linked just before a Shipment Drone launch that needs it.
extern const Commands LaneCommands;
// The Miner's work: a program, Mining Boost, and the saved Mining and Red Star loadouts.
extern const Commands MinerCommands;
extern const Commands MineCommands;
// Not a command: in HomeStarCommandTypes it lets one of the account's own Miners fly to one of its own buildings that
// is not a planet, where it stops, with the waypoint command.
extern const std::string MinerStop;
// The strategic artifact's brake: its transport's legs, Depart Now, and the artifact unloaded onto a planet and loaded
// again.
extern const Commands BrakeCommands;
// A scan job's commands: the scan's own, collecting research and the brake's, with a shipment run's and the drone's
// lane links when it runs shipments and the Miner's, its stop included, when it keeps the Miner at work.
Commands ScanJobCommands(bool shipments, bool mining);

// The game commands the running job may send; none unless it sets them.
void SetHomeStarCommandTypes(Commands types);
Commands HomeStarCommandTypes();

// Hooks the game's send, decrypt and reconnect paths, once per process, before the client connects; `allowed` is the
// set of message types the client may send from now on. The send gate is each build's own
// (callbacks_glue::GateSending): the method every message passes through differs.
void Install(std::set<int> allowed);

// The send gate's check: whether the client may send this message. A refusal, or anything going wrong deciding, is
// logged and noted, and refuses it. With `record`, an allowed message is recorded as sent (packed here); without, the
// build records it itself, with RecordSent.
bool MaySend(hades::game::Object *message, bool record);
// A sent message's plain bytes (its type, then its body), as the client encrypts them.
void RecordSent(const std::vector<uint8_t> &plain);

// Where the tap sends what passes through it: the recording of the current connection (Session implements it).
class Recorder {
public:
    virtual ~Recorder() = default;
    // Whether a message of this type is listed but not written (the login and the handshake).
    virtual bool Withholds(int type) const = 0;
    virtual void Record(const std::string &sender, const std::optional<std::vector<uint8_t>> &plain, int wireBytes) = 0;
    virtual void Note(const std::string &text) = 0;
};

// `password` is the account's password as login.info holds it. Its 16 bytes and its text forms are searched for in
// every message before it is written.
void Begin(Recorder *session, const std::string &password);
void End();

// Null when the command a LogicMessageAddCommand carries may go; otherwise why not.
std::optional<std::string> RefusedHomeStarCommand(game::Object *message);

// The command the user clicked for, about to be given to the client, after RefusedClickedCommand passed it: one send of
// a command of its class for its ship passes the gate, within ClickedWait. ClickedOutcome says whether it went.
void AllowClicked(game::Object *command);
inline constexpr std::chrono::seconds ClickedWait{8};
enum class ClickedState { Waiting, Sent, Lapsed };
// Whether the command allowed has gone (forgotten once Sent or Lapsed).
ClickedState ClickedOutcome(game::Object *command);
// Null when a clicked command may go: a move of one of the account's own ships by the client's own route
// (LogicSetStaticObjectWaypointCommand), a load or unload between one of its own transports and a Quantum Star gate
// (LogicCommandLoadOrUnloadQSArtifact), or a shipment loaded onto one of its own transports
// (LogicLoadJobOnFleetCommand), which the game takes for the star and its stored resources pay for.
std::optional<std::string> RefusedClickedCommand(game::Object *command);

// The move the game's client would send for the same ship and destination (lane_route::For): the same hubs, or none,
// and the same hydrogen.
bool IsClientMove(game::Object *system, game::Object *waypoint);

// A GUID's 16 bytes as .NET lays them out (Guid.ToByteArray), its "D" and "N" texts in lower case; nullopt for text
// that is not a GUID.
struct Guid {
    std::array<uint8_t, 16> bytes;
    std::string d, n;
};
std::optional<Guid> ParseGuid(const std::string &text);

}  // namespace hades::pilot::tap
