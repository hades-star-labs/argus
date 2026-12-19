// What the tests share: the recordings, a recorded login loaded into the game's own client as the C# tests' Fixtures
// do, and the game names they use.
#pragma once

#include "game.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace hades::test {

namespace game = hades::game;

inline constexpr int TicksPerSecond = 20;

// The pilot's recordings (HADES_WATCHER, default /w) and the data tables the client runs on (HADES_TABLES, default
// /game/tables, the version's own tables mounted in place of the recorded ones).
std::string Watcher();
std::string Tables();

// A home star visit made with 6.600 before the update.
inline const char *const MineVisit20 = "session-20261207-155824-mine-20";
// A mining visit (15 November 2026, 08:00:22Z) whose shipment run delivered every shipment it planned.
inline const char *const MineVisit = "session-20261115-080022-mine-1";
// A login that found the account in a Blue Star, not its home star (15 November 2026, 07:50:35Z).
inline const char *const InBlueStar = "session-20261115-075035-mine-1";
// The recorded logins the tests load.
inline const char *const Scan5 = "session-20261114-073007-scan-1";
inline const char *const Scan6 = "session-20261115-093641-scan-1";
inline const char *const Scan7DryRun = "session-20261115-202308-scan-1";
inline const char *const Scan7Evening = "session-20261116-083011-scan-1";
inline const char *const DroneEvening = "session-20261117-053542-scan-1";
inline const char *const AfterAnHourAway = "session-20261117-211812-mine-1";
// The pilot's first live login (14 December 2026): Argus's home star on 6.625, after time away, all 15 checksums
// matching. AfterAnHourAway is a 6.600 recording, which 6.625 cannot read.
inline const char *const AwayOn6625 = "session-20261214-074117-1";
inline const char *const IdleMiner = "session-20261118-001501-mine-1";
inline const char *const StrategicAboard = "session-20261118-012151-mine-1";
inline const char *const BigArtifacts = "session-20261118-083833-mine-3";
inline const char *const ArtifactDuringScan = "session-20261118-142838-scan-1";
inline const char *const StrategicInStation = "session-20261120-014154-mine-3";
inline const char *const Scan12DryRun = "session-20261126-013820-scan-1";
inline const char *const HoldersFull = "session-20261128-225421-mine-1";
inline const char *const LanesActive = "session-20261129-064641-mine-8";

bool Available(const std::string &session);

// A recorded login: its player record (20008) and star (20003) handed to the client's own handlers. One client serves
// every login on the same tables, as in the C# tests.
struct Login {
    game::Ref app;
    game::Ref system;
    game::Ref player;
};
Login Load(const std::string &session);
// The `index`th recorded message of a type in the session, handed to the login's client as the server's.
void Deliver(const Login &login, const std::string &session, int type, size_t index = 0);
// The same login with its `star`th star (20003, from 0) loaded after the first: a later star the login opened.
Login LoadStar(const std::string &session, size_t star);
// The recorder's live check of 14 December 2026: Argus's login, then the corporation's Quantum Star (its second star,
// 5277473504165888) between flare-ups, on 6.625.
inline const char *const QuantumStar6625 = "session-20261214-075433-1";
// A watch-only visit to the corporation's White Star (5680958766776320) of 19 December 2026, 15 minutes: no ships of
// the account's, two Battleships jumping out and a ChainRay drone expiring.
inline const char *const WhiteStarWatch = "session-20261219-081532-ws-2";

// The first recorded message of a type in a session folder, as the wire carried it inside the encryption.
std::vector<uint8_t> Read(const std::string &folder, int type, size_t index = 0);

// A message from its wire bytes (a ushort type, then its fields), made and read by the game's own classes.
game::Object *Unpack(const std::vector<uint8_t> &plain);

// What the game called on LogicCallbacks.Instance, as InstallCallbackHooks counts it.
struct CallbackCounts {
    std::atomic<int> startups{0};
    std::atomic<int> systems{0};
    std::atomic<game::Object *> lastSystem{nullptr};
};
CallbackCounts &Callbacks();
// The hooks that count those calls (fixture.cpp); main.cpp installs them once the runtime has started.
void InstallCallbackHooks();

// The star's state as one line.
struct StarState {
    int counter;
    int subtick;
    int checksum;
};
StarState State(game::Object *system);
void Tick(game::Object *system, long ticks);

// Sends a command offline, as the client and then the server would: the client's own checks, the server's preparation
// (ServerInit), then the command scheduled for the next tick on the given star (Fixtures.Sender). Each command sent is
// added to sent when one is given, and held from collection there.
std::function<bool(game::Object *command)> Sender(game::Object *system, game::Object *player,
                                                  std::vector<game::Handle> *sent = nullptr);

// Ticks the star on, calling step with the seconds played so far, until done says so or the time runs out; the
// seconds played (Fixtures.Play).
double Play(game::Object *system, double limitSeconds, const std::function<void(double seconds)> &step,
            const std::function<bool()> &done);

// While one lives, what the pilot logs goes here rather than to standard output, as the C# tests' Console.SetOut takes
// it: each line as the log writes it, with a newline.
class CapturedLog {
public:
    CapturedLog();
    ~CapturedLog();
    CapturedLog(const CapturedLog &) = delete;
    CapturedLog &operator=(const CapturedLog &) = delete;
    std::string Text() const;
    std::vector<std::string> Lines() const;
    bool Contains(const std::string &part) const { return Text().find(part) != std::string::npos; }
};

extern const game::ClassName ClientApplication;
extern const game::ClassName LogicSolarSystem;
extern const game::MethodName ApplicationUpdate;
extern const game::MethodName SystemTick;
extern const game::FieldName AcknowledgedCheckpoint;

}  // namespace hades::test
