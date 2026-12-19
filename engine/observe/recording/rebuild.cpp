#include "rebuild.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "messages.hpp"
#include "replay.hpp"
#include "service_state.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>

namespace hades::pilot::rebuild {

namespace {

namespace fs = std::filesystem;
using game::Object;

const game::ClassName Message{"Logic", "Logic", "LogicMessage"};
const game::MethodName Unpackage{Message, "Unpackage", 1};
const game::ClassName MessageGenerator{"Logic", "Logic", "LogicMessageGenerator"};
const game::MethodName CreateMessage{MessageGenerator, "createMessageFromType", 1};
const game::ClassName BinaryReader{"mscorlib", "System.IO", "BinaryReader"};

const game::ClassName SolarSystemData{"Logic", "Logic", "LogicMessageSolarSystemData"};
const game::FieldName SnapshotStar{SolarSystemData, "m_solarSystemId"};
const game::FieldName SnapshotBinary{SolarSystemData, "m_solarSystemBinaryCompressed"};
const game::FieldName SnapshotStartingSubtick{SolarSystemData, "m_startingSubtick"};
const game::FieldName SnapshotCallInit{SolarSystemData, "CallInitFunction"};
const game::FieldName SnapshotFastForward{SolarSystemData, "m_numSecondsToFastForward"};
const game::FieldName SnapshotInitialCommands{SolarSystemData, "m_lstInitialCommandsToSchedule"};
const game::FieldName SnapshotHydrogen{SolarSystemData, "OverrideInitialHydrogenAmount"};
const game::FieldName SnapshotCatchUp{SolarSystemData, "StartingSubtickForWSCatchup"};
const game::FieldName SnapshotFuture{SolarSystemData, "ScheduledFutureCommands"};
const game::ClassName ScheduleCommands{"Logic", "Logic", "LogicMessageScheduleCommands"};
const game::FieldName ScheduledStar{ScheduleCommands, "SolarSystemId"};
const game::FieldName ScheduledList{ScheduleCommands, "m_lstCommandsToSchedule"};
const game::ClassName ValidateClientTurn{"Logic", "Logic", "LogicMessageValidateClientTurn"};
const game::FieldName TurnStar{ValidateClientTurn, "SolarSystemID"};
const game::FieldName TurnSubtick{ValidateClientTurn, "m_lastSubtick"};
const game::FieldName TurnChecksum{ValidateClientTurn, "m_checksum"};
const game::ClassName Checkpoint{"Logic", "Logic", "LogicMessageCheckpoint"};
const game::FieldName CheckpointStar{Checkpoint, "StarID"};
const game::FieldName CheckpointSubtick{Checkpoint, "m_subtick"};
const game::ClassName FullPlayerUpdate{"Logic", "Logic", "LogicMessageFullPlayerUpdate"};
const game::FieldName FullPlayerId{FullPlayerUpdate, "m_playerId"};

const game::ClassName LogicCommandManager{"Logic", "Logic", "LogicCommandManager"};
const game::ClassName PendingCommand{LogicCommandManager, "PendingCommand"};
const game::FieldName PendingCmd{PendingCommand, "cmd"};
const game::FieldName PendingSubtick{PendingCommand, "subtick"};
const game::MethodName ScheduleCommand{LogicCommandManager, "ScheduleCommand", 2};
const game::MethodName GetCommandManager{names::LogicSolarSystem, "get_CommandManager", 0};

const game::ClassName Compression{"Logic", "Logic", "Compression"};
const game::MethodName Decompress{Compression, "Decompress", 2};
const game::ClassName ByteBuffer{"Logic", "FlatBuffers", "ByteBuffer"};
const game::MethodName NewByteBuffer{ByteBuffer, ".ctor", {"System.Byte[]"}};
const game::MethodName NewSolarSystem{names::LogicSolarSystem, ".ctor", {"System.Int64"}};
const game::MethodName LoadFromFB{names::LogicSolarSystem, "LoadFromFB", {"FlatBuffers.ByteBuffer"}};
const game::ClassName LogicSolarSystemListener{"Logic", "Logic", "LogicSolarSystemListener"};
const game::MethodName NewListener{LogicSolarSystemListener, ".ctor", 0};
const game::FieldName ListenerField{names::LogicSolarSystem, "Listener"};
const game::MethodName VisitWithSubtick{names::LogicSolarSystem, "VisitSolarSystemWithInitialSubTick", 1};
const game::MethodName OnInitialized{names::LogicSolarSystem, "OnInitialized", 0};
const game::FieldName OwnerHydrogen{names::LogicSolarSystem, "CurrentOwnerPlayerHydrogenAmount"};
const game::MethodName FastForwardSystem{names::LogicSolarSystem, "FastForwardSystem", 1};
const game::FieldName TickConfig{names::LogicSolarSystem, "m_tickConfig"};
const game::MethodName CatchUpToSubtick{names::LogicSolarSystem, "CatchUpToSubtick", 3};
const game::MethodName CalculateChecksum{names::LogicSolarSystem, "CalculateChecksum", 0};
const game::MethodName SystemTick{names::LogicSolarSystem, "Tick", 0};
const game::MethodName IsValidForSystem{names::LogicCommand, "IsValidCommandForSolarSystem", 2};
const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName AllPlayers{names::LogicSolarSystem, "m_lstAllPlayersInThisSystem"};
const game::ClassName LogicPlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::FieldName InfoPlayerName{LogicPlayerInfo, "PlayerName"};
const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::FieldName LastDamager{LogicCapitalShip, "LastDamagerPlayerId"};
const game::MethodName GetCurrentHP{LogicCapitalShip, "get_CurrentHP", 0};
const game::FieldName JumpStatus{LogicCapitalShip, "JumpStatus"};
const game::FieldName PendingJump{LogicCapitalShip, "PendingJump"};
const game::FieldName DestroyedPendingJump{LogicCapitalShip, "DestroyedPendingJump"};
const game::FieldName DroneLifetimeTicks{LogicCapitalShip, "m_droneLifetimeTicks"};
const game::MethodName GetMaxHP{LogicCapitalShip, "get_MaxHP", 0};

// LogicTime.CONST_TicksPerSecond, which C# code has compiled in.
int TicksPerSecondConstant() {
    static const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
    static const game::FieldName Constant{LogicTime, "CONST_TicksPerSecond"};
    static const int value = Constant.Constant<int>();
    return value;
}

// The game objects read from a session, held from collection while the mode runs.
std::vector<std::unique_ptr<game::Handle>> &Held() {
    static std::vector<std::unique_ptr<game::Handle>> held;
    return held;
}

Object *Hold(Object *object) {
    if (object) Held().push_back(std::make_unique<game::Handle>(object));
    return object;
}

std::vector<uint8_t> ReadFile(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("could not read " + path.string());
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
}

std::vector<std::string> Split(const std::string &line, char separator) {
    std::vector<std::string> cells;
    std::string cell;
    std::istringstream stream(line);
    while (std::getline(stream, cell, separator)) cells.push_back(cell);
    if (!line.empty() && line.back() == separator) cells.emplace_back();
    return cells;
}

std::vector<std::pair<int, Object *>> Pending(Object *list) {
    std::vector<std::pair<int, Object *>> commands;
    if (!list) return commands;
    for (Object *pending : objects::ListItems(reinterpret_cast<game::List<Object *> *>(list), "pending commands")) {
        commands.emplace_back(PendingSubtick.Read<int>(pending), Hold(PendingCmd.Read<Object *>(pending)));
    }
    return commands;
}

double Round1(double value) { return std::nearbyint(value * 10) / 10; }

// The star set up from its snapshot as the client sets it up (LogicMessageSolarSystemDataHandler), fast-forward
// included, which fast_forward.cpp's hook writes down.
Object *Load(Object *snapshot) {
    game::ByteArray *saved = nullptr;
    game::RunStatic<void>(Decompress, SnapshotBinary.Read<game::ByteArray *>(snapshot), &saved);
    Object *system = names::LogicSolarSystem.Get().CreateNewInstance();
    game::Run<void>(NewSolarSystem, system, SnapshotStar.Read<int64_t>(snapshot));
    Object *listener = LogicSolarSystemListener.Get().CreateNewInstance();
    game::Run<void>(NewListener, listener);
    ListenerField.Write(system, listener);
    Object *buffer = ByteBuffer.Get().CreateNewInstance();
    game::Run<void>(NewByteBuffer, buffer, saved);
    game::Run<void>(LoadFromFB, system, buffer);
    Object *initial = SnapshotInitialCommands.Read<Object *>(snapshot);
    int hydrogen = SnapshotHydrogen.Read<int>(snapshot);
    int fastForward = SnapshotFastForward.Read<int>(snapshot);
    std::cout << "  snapshot: starts at subtick " << SnapshotStartingSubtick.Read<int>(snapshot) << ", init call "
              << (SnapshotCallInit.Read<bool>(snapshot) ? "True" : "False") << ", fast forward " << fastForward
              << " s, " << (initial ? reinterpret_cast<game::List<Object *> *>(initial)->size : 0)
              << " commands already scheduled, " << game::Bytes(saved).size() << " bytes";
    // Orders a player set ahead of time (a White Star's time machine), held by the server for later ticks.
    if (Object *future = SnapshotFuture.Read<Object *>(snapshot)) {
        int ticks = 0, orders = 0;
        game::ForEachEntry<int32_t, Object *>(future, [&](int32_t, Object *list) {
            ticks++;
            orders += list ? reinterpret_cast<game::List<Object *> *>(list)->size : 0;
        });
        std::cout << ", " << orders << " orders held for " << ticks << " later ticks";
    } else {
        std::cout << ", no orders held for later ticks";
    }
    if (hydrogen != -1) {
        std::cout << ", owner hydrogen " << hydrogen << " (the save holds " << OwnerHydrogen.Read<int>(system) << ")";
    }
    std::cout << std::endl;
    game::Run<void>(VisitWithSubtick, system, SnapshotStartingSubtick.Read<int>(snapshot));
    if (SnapshotCallInit.Read<bool>(snapshot)) game::Run<void>(OnInitialized, system);
    // The star checksum counts the owner's hydrogen, and the message can carry a newer figure than the save inside it;
    // the client applies it at this point.
    if (hydrogen != -1) OwnerHydrogen.Write<int>(system, hydrogen);
    if (fastForward > 0) game::Run<void>(FastForwardSystem, system, fastForward);
    if (TickConfig.Read<Object *>(system)) {
        game::Run<void>(CatchUpToSubtick, system, SnapshotCatchUp.Read<int>(snapshot),
                        SnapshotFuture.Read<Object *>(snapshot), static_cast<Object *>(nullptr));
    }
    Object *manager = game::Run<Object *>(GetCommandManager, system);
    for (const auto &[subtick, command] : Pending(initial)) game::Run<void>(ScheduleCommand, manager, command, subtick);
    return system;
}

// A player's name as the star knows it: "Cerberus" for 0, "player <id>" for one it does not name.
std::string PlayerName(Object *system, int64_t player) {
    if (player == 0) return "Cerberus";
    auto info = objects::DictionaryGet<int64_t, Object *>(AllPlayers.Read<Object *>(system), player);
    game::String *name = info && *info ? InfoPlayerName.Read<game::String *>(*info) : nullptr;
    std::string text = name ? game::Text(name) : "";
    return text.empty() ? "player " + std::to_string(player) : text;
}

std::string ShipLabel(Object *ship) {
    return objects::NameOfData(objects::ShipData(ship)).value_or("?") + " " +
           std::to_string(ShipUpgradeLevel.Read<int>(ship) + 1);
}

void WriteText(const fs::path &path, const std::string &text) {
    fs::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        if (!out) throw std::runtime_error("could not write " + temporary.string());
        out << text;
    }
    fs::rename(temporary, path);
}

std::optional<bool> RunVisit(const std::string &sessionFolder, int64_t starId, const Visit &visit,
                             const std::string &suffix, size_t number, const Step &step, int64_t localPlayerId,
                             bool write, const Ahead &ahead) {
    using service::Json;
    Object *system = Load(visit.Snapshot);
    game::Handle held(system);
    int startSubtick = names::CurrentSubtick(system);
    // The files capture's rebuild writes: rebuild-<star><suffix>.json, every command and whether it ran, every ship
    // lost, player Battleships' hulls every 5 s, what is left; and replay-<star><suffix>.json for the replay viewer,
    // with the commands and losses. Not ported: the Quantum Star base's destroyed effect (the listener's
    // PlayQSBaseDestroyedEffectAtPosition), and shipments- and home- for the local player's home star, which the
    // service writes itself.
    std::unique_ptr<replay::Recorder> replay;
    struct Alive {
        std::string name;
        int64_t owner;
        int hp;
        int64_t lastDamager;
        rebuild::LastSeen seen;
    };
    std::map<int, Alive> alive;
    Json losses = Json::array(), hulls = Json::array(), ran = Json::array(), checksums = Json::array();
    auto watch = [&](double at) {
        std::set<int> seen;
        for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(system))) {
            int id = objects::ObjectId(ship);
            seen.insert(id);
            int hp = game::Run<int>(GetCurrentHP, ship);
            alive[id] = {
                ShipLabel(ship),
                objects::Owner(ship),
                hp,
                LastDamager.Read<int64_t>(ship),
                {hp, JumpStatus.Read<int>(ship) != 0 || PendingJump.Read<bool>(ship),
                 DestroyedPendingJump.Read<bool>(ship), objects::IsDrone(ship), DroneLifetimeTicks.Read<int>(ship)}};
        }
        for (auto it = alive.begin(); it != alive.end();) {
            if (seen.count(it->first)) {
                ++it;
                continue;
            }
            std::string how = rebuild::HowLost(it->second.seen);
            losses.push_back({{"seconds", at},
                              {"ship", it->second.name},
                              {"owner", PlayerName(system, it->second.owner)},
                              {"how", how},
                              {"lastHull", it->second.hp},
                              {"lastDamagedBy", PlayerName(system, it->second.lastDamager)}});
            replay->Lost(it->first, it->second.lastDamager, how);
            it = alive.erase(it);
        }
    };
    // Commands for ticks the snapshot already holds were run on the server before it was taken.
    std::vector<std::pair<int, Object *>> commands;
    for (const auto &pending : visit.Commands) {
        if (pending.first > startSubtick) commands.push_back(pending);
    }
    Object *manager = game::Run<Object *>(GetCommandManager, system);
    for (const auto &[subtick, command] : commands) game::Run<void>(ScheduleCommand, manager, command, subtick);
    auto seconds = [&] { return (names::CurrentSubtick(system) - startSubtick) / (double)TicksPerSecondConstant(); };
    int compared = 0, matched = 0, rejected = 0;
    std::optional<double> firstMismatch;
    auto compare = [&] {
        auto client = visit.ClientChecksums.find(names::CurrentSubtick(system));
        if (client == visit.ClientChecksums.end()) return;
        int rebuilt = game::Run<int>(CalculateChecksum, system);
        compared++;
        matched += rebuilt == client->second ? 1 : 0;
        if (!firstMismatch && rebuilt != client->second) firstMismatch = Round1(seconds());
        if (write) {
            checksums.push_back({{"seconds", Round1(seconds())},
                                 {"subtick", names::CurrentSubtick(system)},
                                 {"client", client->second},
                                 {"rebuilt", rebuilt},
                                 {"match", rebuilt == client->second}});
        }
    };
    if (write) {
        replay = std::make_unique<replay::Recorder>(system, startSubtick, localPlayerId, std::nullopt);
        if (std::optional<int64_t> ours = OurAlliance(sessionFolder)) replay->SetOurAlliance(*ours);
        watch(0);
        replay->Sample();
    }
    compare();
    if (step) step(system, number, visit.ArrivalSeconds + seconds());
    int end = visit.LastCheckpoint;
    for (const auto &pending : commands) end = std::max(end, pending.first);
    while (names::CurrentSubtick(system) < end) {
        int next = names::CurrentSubtick(system) + 1;
        for (const auto &[subtick, command] : commands) {
            if (subtick != next) continue;
            int64_t player = CommandPlayer.Read<int64_t>(command);
            bool valid = game::CallVirtual<bool>(command, IsValidForSystem, system, player);
            rejected += valid ? 0 : 1;
            if (write) {
                std::string name = game::ClassOf(command);
                ran.push_back({{"seconds", Round1(seconds())},
                               {"command", name.substr(name.find_last_of('.') + 1)},
                               {"player", PlayerName(system, player)},
                               {"ran", valid}});
                replay->Command(command, valid);
            }
        }
        game::Run<void>(SystemTick, system);
        if (write) {
            watch(Round1(seconds()));
            replay->Sample();
            int ticksIn = names::CurrentSubtick(system) - startSubtick;
            if (ticksIn % (5 * TicksPerSecondConstant()) == 0) {
                Json battleships = Json::array();
                for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(system))) {
                    if (objects::Owner(ship) == 0 ||
                        objects::NameOfData(objects::ShipData(ship)) != std::optional<std::string>("Battleship"))
                        continue;
                    battleships.push_back({{"owner", PlayerName(system, objects::Owner(ship))},
                                           {"hull", game::Run<int>(GetCurrentHP, ship)},
                                           {"maxHull", game::Run<int>(GetMaxHP, ship)}});
                }
                hulls.push_back({{"seconds", Round1(seconds())}, {"battleships", battleships}});
            }
        }
        compare();
        if (step) step(system, number, visit.ArrivalSeconds + seconds());
    }
    std::cout << "rebuilt " << std::llround(seconds()) << " s of star " << starId
              << (suffix.empty() ? "" : ", visit " + suffix.substr(1)) << ": " << commands.size() << " commands ("
              << rejected << " skipped as invalid)" << std::endl;
    std::ostringstream verdict;
    if (compared == 0) {
        verdict << "none fall inside the rebuilt ticks";
    } else if (matched == compared) {
        verdict << "all match";
    } else {
        verdict << "first mismatch at " << *firstMismatch << " s";
    }
    std::cout << "client checksums: " << visit.ClientChecksums.size() << " sent, " << compared << " compared, "
              << matched << " match; " << verdict.str() << std::endl;
    if (visit.Gaps > 0) {
        std::cout << "the recording lost " << visit.Gaps
                  << " messages of this visit (not decrypted, missing or cut short): "
                  << "the rebuild runs without them" << std::endl;
    }
    if (write) {
        Json survivors = Json::object();
        for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(system))) {
            Json &owned = survivors[PlayerName(system, objects::Owner(ship))];
            std::string name = objects::NameOfData(objects::ShipData(ship)).value_or("?");
            owned[name] = (owned.contains(name) ? owned.at(name).get<int>() : 0) + 1;
        }
        Json result = {{"star", starId},
                       {"seconds", Round1(seconds())},
                       {"commands", ran.size()},
                       {"rejected", rejected},
                       {"clientChecksums",
                        {{"sent", visit.ClientChecksums.size()},
                         {"compared", compared},
                         {"matched", matched},
                         {"firstMismatchSeconds", firstMismatch ? Json(*firstMismatch) : Json()}}},
                       {"checksums", checksums},
                       {"ran", ran},
                       {"losses", losses},
                       {"hulls", hulls},
                       {"survivors", survivors}};
        if (visit.Gaps > 0)
            result["recordingGaps"] = visit.Gaps;  // only then, so a whole recording's file is as before
        std::string stem = std::to_string(starId) + suffix + ".json";
        WriteText(fs::path(sessionFolder) / ("rebuild-" + stem), result.dump(2));
        WriteText(fs::path(sessionFolder) / ("replay-" + stem), replay->ToJson(starId).dump());
        std::cout << "written to rebuild-" << stem << " and replay-" << stem << " (" << losses.size() << " ships lost)"
                  << std::endl;
    }
    if (ahead.Seconds > 0) {
        int ticks = (int)std::lround(ahead.Seconds * TicksPerSecondConstant());
        std::cout << "looking " << std::llround(ahead.Seconds) << " s ahead with no new orders" << std::endl;
        for (int tick = 0; tick < ticks; tick++) {
            game::Run<void>(SystemTick, system);
            if (ahead.OnTick) ahead.OnTick(system, number, visit.ArrivalSeconds + seconds());
        }
    }
    if (compared == 0) return std::nullopt;
    return matched == compared;
}

}  // namespace

// A recording is best effort, so a message file may be cut short (the recorder stopped mid-write). The game's decoder
// would read past its end and throw (on NativeAOT, stopping the process), so it reads the bytes followed by zeros;
// a message it read past the real end of is dropped as cut (nullptr), as one it cannot make.
constexpr size_t UnpackPadding = 64 * 1024;
// How much a whole message's file is smaller than the index's size of it on the wire: the frame's header and the
// encryption's padding, 0 to 16 bytes in all 4,568,947 messages recorded by 16 December 2026. A file smaller by more is
// cut short.
constexpr int64_t MostWireOverhead = 16;

Object *Unpack(const std::vector<uint8_t> &plain) {
    if (plain.size() < 2) return nullptr;
    int type = messages::TypeOf(plain);
    Object *message = nullptr;
    try {
        message = game::RunStatic<Object *>(CreateMessage, type);
    } catch (const game::GameException &) {
        return nullptr;
    }
    if (!message) return nullptr;
    std::vector<uint8_t> padded(plain);
    padded.resize(plain.size() + UnpackPadding, 0);
    Object *stream = nullptr;
    Object *reader = game::NewBinaryReader(padded, &stream);
    // The type, already read from the bytes, is skipped as the C# reader's ReadUInt16 skips it.
    static const game::MethodName ReadUInt16{BinaryReader, "ReadUInt16", 0};
    game::CallVirtual<uint16_t>(reader, ReadUInt16);
    game::CallVirtual<void>(message, Unpackage, reader);
    if (game::StreamPosition(stream) > (int64_t)plain.size()) return nullptr;  // cut short
    return message;
}

std::pair<std::vector<Visit>, int64_t> ReadVisits(const std::string &sessionFolder, int64_t starId) {
    std::ifstream index(fs::path(sessionFolder) / "index.tsv");
    if (!index) throw std::runtime_error("could not read " + sessionFolder + "/index.tsv");
    std::string line;
    std::getline(index, line);
    // Each message's file, or an empty path for one the recording lost (listed as not decrypted). Withheld messages
    // were never meant to be kept, so they are no gap.
    struct Listed {
        double seconds;
        fs::path file;
        int64_t wireBytes;
    };
    std::vector<Listed> files;
    while (std::getline(index, line)) {
        std::vector<std::string> cells = Split(line, '\t');
        if (cells.size() >= 4 && cells[3] == "(not decrypted)") {
            files.push_back({std::stod(cells[0]), fs::path(), 0});
            continue;
        }
        if (cells.size() < 6 || cells[5].size() < 4 || cells[5].compare(cells[5].size() - 4, 4, ".bin") != 0) continue;
        int64_t wire = 0;
        try {
            wire = std::stoll(cells[4]);
        } catch (const std::exception &) {
        }
        files.push_back({std::stod(cells[0]), fs::path(sessionFolder) / cells[5], wire});
    }
    int64_t localPlayerId = 0;
    std::vector<Visit> visits;
    Visit *current = nullptr;
    int lostBeforeVisits = 0;
    for (const auto &[seconds, file, wireBytes] : files) {
        std::ifstream in(file, std::ios::binary);
        Object *message = nullptr;
        std::string why = file.empty() ? "not decrypted" : "missing";
        if (!file.empty() && in) {
            std::vector<uint8_t> plain((std::istreambuf_iterator<char>(in)), {});
            // Cut short, by the size the index gives it on the wire: never handed to the game's decoder, which would
            // read past its end (MostWireOverhead).
            if (wireBytes > 0 && (int64_t)plain.size() + MostWireOverhead < wireBytes) {
                why =
                    "cut short: " + std::to_string(plain.size()) + " of about " + std::to_string(wireBytes) + " bytes";
                plain.clear();
            } else if (plain.size() < 2) {
                why = "empty: " + std::to_string(plain.size()) + " bytes";
            } else {
                why = "read past its end by the game's decoder";
            }
            // Too short to say its type, or not one the game knows, is a gap too; an unknown type reads as null.
            message = plain.size() >= 2 ? Unpack(plain) : nullptr;
            if (!message && plain.size() >= 2 && messages::NameOf(messages::TypeOf(plain)) == "unknown") continue;
        }
        if (!message) {
            std::cout << "recording gap: " << (file.empty() ? "a message" : file.filename().string()) << " at "
                      << seconds << " s, " << why << std::endl;
            if (current)
                current->Gaps++;
            else
                lostBeforeVisits++;
            continue;
        }
        if (game::IsA(message, FullPlayerUpdate)) {
            if (localPlayerId == 0) localPlayerId = FullPlayerId.Read<int64_t>(message);
        } else if (game::IsA(message, SolarSystemData) && SnapshotStar.Read<int64_t>(message) == starId) {
            Visit visit;
            visit.Snapshot = Hold(message);
            visit.ArrivalSeconds = seconds;
            visit.Present = true;
            visits.push_back(std::move(visit));
            current = &visits.back();
        } else if (current && game::IsA(message, SolarSystemData)) {
            current->Present = false;
        } else if (current && game::IsA(message, ScheduleCommands) && ScheduledStar.Read<int64_t>(message) == starId) {
            for (const auto &pending : Pending(ScheduledList.Read<Object *>(message)))
                current->Commands.push_back(pending);
        } else if (current && game::IsA(message, ValidateClientTurn) && TurnStar.Read<int64_t>(message) == starId) {
            current->ClientChecksums[TurnSubtick.Read<int>(message)] = TurnChecksum.Read<int>(message);
        } else if (current && game::IsA(message, Checkpoint) && CheckpointStar.Read<int64_t>(message) == starId) {
            current->LastCheckpoint = std::max(current->LastCheckpoint, CheckpointSubtick.Read<int>(message));
        }
    }
    if (lostBeforeVisits > 0) {
        std::cout << "the recording lost " << lostBeforeVisits << " messages before the star's first snapshot"
                  << std::endl;
    }
    return {std::move(visits), localPlayerId};
}

double SessionStart(const std::string &sessionFolder) {
    std::string name = fs::path(sessionFolder.substr(0, sessionFolder.find_last_not_of('/') + 1)).filename().string();
    std::vector<std::string> parts = Split(name, '-');
    if (parts.size() < 3 || parts[1].size() != 8 || parts[2].size() != 6) return 0;
    std::tm when{};
    std::istringstream text(parts[1] + parts[2]);
    text >> std::get_time(&when, "%Y%m%d%H%M%S");
    if (text.fail()) return 0;
    return (double)timegm(&when);
}

std::vector<std::optional<bool>> Run(const std::string &sessionFolder, int64_t starId, const Step &step, bool write,
                                     const Ahead &ahead) {
    auto [visits, localPlayerId] = ReadVisits(sessionFolder, starId);
    std::vector<std::optional<bool>> matched;
    if (visits.empty()) {
        std::cout << "no snapshot of star " << starId << " in this session" << std::endl;
        return matched;
    }
    for (size_t i = 0; i < visits.size(); i++) {
        matched.push_back(RunVisit(sessionFolder, starId, visits[i],
                                   visits.size() == 1 ? "" : "-" + std::to_string(i + 1), i + 1, step, localPlayerId,
                                   write, i + 1 == visits.size() ? ahead : Ahead{}));
    }
    return matched;
}

std::optional<int64_t> OurAlliance(const std::string &sessionFolder) {
    std::vector<fs::path> files;
    for (const auto &entry : fs::directory_iterator(sessionFolder)) {
        std::string name = entry.path().filename().string();
        if (name.size() > 12 && name.substr(name.size() - 12) == "-player.json") files.push_back(entry.path());
    }
    if (files.empty()) return std::nullopt;
    std::sort(files.begin(), files.end());
    std::ifstream in(files.front());
    auto player = service::Json::parse(in, nullptr, false);
    if (player.is_discarded() || !player.contains("allianceId") || !player.at("allianceId").is_number_integer())
        return std::nullopt;
    int64_t id = player.at("allianceId");
    return id != 0 ? std::optional(id) : std::nullopt;
}

std::string Label(Object *ship) { return ShipLabel(ship); }

LastSeen See(Object *ship) {
    return {game::Run<int>(GetCurrentHP, ship), JumpStatus.Read<int>(ship) != 0 || PendingJump.Read<bool>(ship),
            DestroyedPendingJump.Read<bool>(ship), objects::IsDrone(ship), DroneLifetimeTicks.Read<int>(ship)};
}

std::string HowLost(const LastSeen &seen) {
    if (seen.Hull <= 0 || seen.DestroyedPendingJump) return "destroyed";
    if (seen.Jumping) return "jumped";
    if (seen.Drone && seen.DroneLifetimeTicks <= 1) return "expired";
    return "destroyed";
}

namespace {

// The star of a session's first snapshot, or with `last` its last.
int64_t StarAt(const std::string &sessionFolder, bool last) {
    std::string suffix = "-server-" + std::to_string(messages::SolarSystemData.Type()) + ".bin";
    std::vector<std::string> found;
    for (const auto &entry : fs::directory_iterator(sessionFolder)) {
        std::string name = entry.path().filename().string();
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            found.push_back(entry.path().string());
        }
    }
    std::sort(found.begin(), found.end());
    if (last) std::reverse(found.begin(), found.end());
    for (const std::string &path : found) {
        Object *message = Unpack(ReadFile(path));
        if (message && game::IsA(message, SolarSystemData)) return SnapshotStar.Read<int64_t>(message);
    }
    return 0;
}

}  // namespace

int64_t FirstStar(const std::string &sessionFolder) { return StarAt(sessionFolder, false); }

int64_t LastStar(const std::string &sessionFolder) { return StarAt(sessionFolder, true); }

}  // namespace hades::pilot::rebuild
