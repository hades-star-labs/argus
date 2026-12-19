// The end of a scan login while its plan is still being worked out. The scan job plans on a thread of its own (its
// Aside), from a copy of the star; a login can end at any moment, as when the phone takes the account, and the job then
// shuts the client down (ClientApplication.Shutdown) as every login's end does. The service's next login, which can
// follow in the same second, makes a new client.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "home_star.hpp"
#include "program.hpp"
#include "scan_plan.hpp"

#include <atomic>
#include <chrono>
#include <string>

using namespace hades;
namespace names = hades::pilot::names;
namespace home_star = hades::pilot::home_star;
namespace program = hades::pilot::program;
namespace scan = hades::pilot::scan;
using game::Object;

namespace {

const game::MethodName Shutdown{names::ClientApplication, "Shutdown", 0};
const game::FieldName IsRunning{names::ClientApplication, "m_isRunning"};
const game::MethodName NewApplication{names::ClientApplication, ".ctor", 2};
const game::FieldName ApplicationInstance{names::ClientApplication, "Instance"};

}  // namespace

// Scan 5's login, its hex 4 planned over a 48-hour wait as the live scan is, on a thread given a stop flag as the scan
// job's work aside is. A moment after the plan has begun the login ends: the flag is set and the thread waited for,
// then the client is shut down and the next login's client made. The plan ends at its next tick (PlanStopped), and the
// process goes on. A plan left running through the next login's new client fails in the game's ship code
// (LogicCapitalShip.UpdatePosition), which on this runtime ends the process.
TEST_CASE("A plan under way is stopped before its login's client goes") {
    auto login = test::Load(test::Scan5);
    auto [q, r] = test::Hex(4);
    game::Handle copy(home_star::Copy(login.system));
    Object *sector = test::Sector(copy.Get(), q, r);
    game::Handle scanner(test::AvailableScanner(copy.Get(), test::PlayerId(login.player), sector));
    REQUIRE(scanner.Get());
    int scanTicks = test::UnlockTime(sector, copy.Get()) * test::TicksPerSecond;
    int waitTicks = 48 * 3600 * test::TicksPerSecond;

    std::atomic<bool> stop{false}, started{false}, done{false};
    bool stopped = false;
    std::thread planning = game::GameThread([&] {
        scan::SetPlanStop(&stop);
        started = true;
        try {
            scan::PlanScanFinish(copy.Get(), scanner.Get(), test::Hex(4), false, scanTicks, waitTicks, 0, std::nullopt,
                                 std::nullopt, std::nullopt, std::nullopt, std::nullopt, false, nullptr, 0);
        } catch (const scan::PlanStopped &) {
            stopped = true;
        }
        scan::SetPlanStop(nullptr);
        done = true;
    });
    while (!started) game::Sleep(std::chrono::milliseconds(1));
    game::Sleep(std::chrono::milliseconds(200));
    bool stillPlanning = !done;
    stop = true;
    {
        game::Blocking blocking;
        planning.join();
    }
    game::Invoke([&] { Shutdown.As<void>()[login.app.Get()](); });
    program::EndConnection();
    game::Handle next(names::ClientApplication.Get().CreateNewInstance());
    game::Invoke([&] { NewApplication.As<void>()[next.Get()](false, game::NewString(test::Tables())); });
    IsRunning.Write(login.app.Get(), true);
    ApplicationInstance.Write(nullptr, login.app.Get());

    CHECK(stillPlanning);
    CHECK(stopped);
}
