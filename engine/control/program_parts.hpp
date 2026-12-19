// The parts of the program the pilot's modes share: the stop flags, making a client and its account provider,
// connecting and leaving, the data tables kept beside recordings, and the ticker that drives the client.
#pragma once

#include "callbacks.hpp"
#include "game.hpp"
#include "log.hpp"
#include "messages.hpp"
#include "home_live.hpp"
#include "orders.hpp"
#include "outcomes.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>

namespace hades::pilot {
class ShipmentDuty;
}

namespace hades::pilot::program::parts {

using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;

// Set by SIGTERM and SIGINT, both. `stopping` ends the connection under way and is also how the service interrupts a
// login (it clears it before each); `shutdown` is the process's own end.
extern std::atomic<bool> stopping;
extern std::atomic<bool> shutdown;
// The SIGTERM and SIGINT handler that sets both.
void Stop(int);
// The client's platform setting, and the game's value for Android, which the pilot runs as.
extern const game::FieldName AppPlatform;
extern const game::MethodName PlatformAndroid;
// `link`: writes <state>/login.info from a Link Device code. `run`: logs in and records until stopped.
int Link(const std::string &state, const std::string &code, Callbacks &callbacks);
int Run(const std::string &state, const std::string &outFolder, int64_t star, Callbacks &callbacks);

constexpr Seconds StallLimit = std::chrono::seconds(5);

game::Object *NewApp(const std::string &state);
game::Object *NewAccounts(const std::string &folder);
bool HasAccount(game::Object *accounts);
game::Object *NewMessage(const messages::MessageClass &type);
void Send(game::Object *app, game::Object *message);
// The account's password as login.info holds it, for the allow list to keep out of recordings (tap::Begin).
std::string Password(game::Object *accounts);
void ConnectAndLogIn(game::Object *app, game::Object *accounts, Callbacks &callbacks);
void ShutDown(game::Object *app);
void Leave(game::Object *app);
void Wait(std::optional<Seconds> time);
std::string UtcNow(const char *format);
std::string ReadText(const std::string &path);
std::string KeepTables(const std::string &state, const std::string &outFolder);
// A login refusal no retry cures: an account the server does not know, a client version it will not take, a ban.
bool IsRefusal(std::optional<int> reason);
// The service's switches for the jobs: the Shipment Drone, mining and research, each on unless the service's requests
// turn it off; and the shipment duty of the login under way, for the service's view of it.
extern std::atomic<bool> drones;
extern std::atomic<bool> miningOn;
extern std::atomic<bool> research;
extern std::atomic<ShipmentDuty *> activeShipping;
// ClientApplication.SendClientCommand: the client's own checks, then the command to the server.
bool SendCommand(game::Object *app, game::Object *command);
// The mine mode (mine_job.cpp).
inline constexpr int DefaultMineEveryMinutes = 60;
inline constexpr int DefaultMineJitterMinutes = 10;
int Mine(const std::string &state, const std::string &outFolder, int everyMinutes, int jitterMinutes, bool once,
         bool dryRun, bool mining, bool shipments, int firstInMinutes, Callbacks &callbacks);
// Room for a shipment plan of up to its time limit and the runs after it.
inline const utc::Ticks MineVisitLimit = utc::Minutes(120);
// A --once visit flies runs until none is ready, so it is bounded only by the server, which ends every login after six
// hours.
inline const utc::Ticks OnceVisitLimit = utc::Minutes(330);

// One mining visit (mine_job.cpp), as the service makes them: not --once. Returns the reason its connection ended
// before it left, or none.
std::optional<int> MineVisitOnce(const std::string &state, const std::string &outFolder, int number, bool dryRun,
                                 bool mining, bool shipments, Callbacks &callbacks);
// The home mode (home_watch.cpp): watch-only logins to the account's home star, one per window of UTC times.
int WatchHome(const std::string &state, const std::string &outFolder, const std::string &windowsText,
              Callbacks &callbacks);
extern const game::FieldName CurrentAccountProvider;
extern const game::MethodName Update;

// Calls ClientApplication.Update as the game's front end does each frame, with the seconds since the last call. Each
// call handles at most one message from the server, ticks the star up to the server's latest checkpoint and sends the
// checksum the server asks for each turn.
class Ticker {
public:
    explicit Ticker(game::Object *app) : app_(app) {}

    Seconds Elapsed() const { return Clock::now() - start_; }

    void Step() {
        auto now = Clock::now();
        Seconds gap = now - last_;
        if (stepped_ && gap > StallLimit) {
            char text[64];
            std::snprintf(text, sizeof text, "%.1f", gap.count());
            log::Line(std::string("LOCAL: the client stalled for ") + text + " s");
        }
        last_ = now;
        stepped_ = true;
        try {
            game::Invoke([&] { Update.As<void>()[app_]((float)gap.count()); });
            orders::Step(app_.Get());
            home_live::Flush();
            outcomes::Check();
        } catch (const std::exception &error) {
            if (++errors_ <= 20) log::Line(std::string("error in the client's update: ") + error.what());
        }
    }

private:
    game::Ref app_;
    Clock::time_point start_ = Clock::now();
    Clock::time_point last_ = start_;
    bool stepped_ = false;
    int errors_ = 0;
};

// A login that settles in a star other than its home star (the server keeps the star the account last visited, so the
// login after a Quantum Star watch lands there) visits its home star, as the game's star map does
// (ModeManager.visitSystem), a few times at most.
class HomeVisit {
public:
    // True while the client is on its way home: the caller waits and lets the star settle again. False in the home
    // star, or once the visits are spent, when the caller finds the client is not in its home star.
    bool Underway(game::Object *app, game::Object *system, game::Object *player, Seconds now);

private:
    std::optional<Seconds> last_;
    int visits_ = 0;
};

}  // namespace hades::pilot::program::parts
