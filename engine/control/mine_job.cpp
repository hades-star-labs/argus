// `mine --state <folder> --out <folder> [--every <minutes>] [--jitter <minutes>] [--mining yes|no] [--shipments yes|no]
// [--once yes] [--dry-run yes]`: keeps the home account's Miners mining its home star, as a player who looks in now and
// then does. The pilot may only take actions that only affect that home star; the allow list admits only the commands
// this sends (tap::MineCommands).
//
// The game mines by itself once given a program (LogicMiningComponent): the Miner works through its program's sectors
// in order, takes its hold to the nearest planet when it is full or an asteroid field runs dry, and goes back, until
// the sectors are bare; then it stops and the game says it needs orders. So each visit:
// 1. logs in and looks over the star for a while (LookAround) once it has loaded;
// 2. unless --mining no, for each of the account's Miners with nothing to do, while the hydrogen storage has room,
//    picks a program (mining::PlanMining), never the reserve sectors;
// 3. first puts each Miner it has work for in the saved Mining loadout when it wears the saved Red Star loadout, after
//    a pause; then gives each program after a pause (BeforeOrder);
// 4. once a Miner is mining, activates its Mining Boost after a pause, when the module is ready. A Miner just given a
//    program is waited for, up to MiningStartWait, while it flies to its first asteroid field. Once every Miner has
//    worked through its program and been idle for MinerIdleBefore, it plans again (MorePrograms) and goes on from
//    step 3 while asteroid fields still hold hydrogen the Miners can take;
// 5. at the same time, each with its own pauses, runs the shipments (unless --shipments no; ShipmentDuty, shared with
//    the scan job);
// 6. collects finished research at the account's research station (ResearchDuty, shared with the scan job);
// 7. stays while the work goes on, so the live view follows it: until each Miner has worked through its last program
//    and been idle for MinerIdleBefore, within MineVisitLimit (OnceVisitLimit with --once); then, after a pause, puts
//    the Red Star loadout back on each Miner this job put in the Mining loadout (miner_loadout::Owed); then stays a
//    while longer (StayAfter) and leaves. Research is still collected during StayAfter, and research ready when it is
//    over is collected before leaving, waited for up to ResearchLeaveWait.
// Visits come every --every minutes (60) plus up to --jitter (10) at random, the first at once or after --first-in
// minutes. A visit logs the account out of any other device, and when another device logs it in during a visit (103)
// the job waits InUseElsewhereWait before the next. --once makes one visit; --dry-run makes one visit that plans and
// sends nothing.
#include "program.hpp"
#include "program_parts.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_live.hpp"
#include "home_star.hpp"
#include "mining.hpp"
#include "pace.hpp"
#include "research_duty.hpp"
#include "rules.hpp"
#include "session.hpp"
#include "shipment_duty.hpp"
#include "tap.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <memory>
#include <random>
#include <thread>

namespace hades::pilot::program::parts {

namespace {

namespace fs = std::filesystem;
using game::Object;
using namespace objects;
using namespace std::chrono_literals;
using utc::Ticks;

// Seconds, as a person takes them (pace.hpp).
constexpr pace::Range LookAround = pace::LookAround;
constexpr pace::Range BeforeOrder = pace::BeforeOrder;
constexpr pace::Range StayAfter = pace::StayAfter;
const Ticks InUseElsewhereWait = utc::Minutes(180);
const Ticks MiningStartWait = utc::Minutes(6);
const Ticks MinerIdleBefore = utc::Seconds(20);
const Ticks ResearchLeaveWait = utc::Seconds(60);
// The scan job's settle time (ScanJob.ScanSettle): the star is looked at this long after it loads, before anything.
const Ticks ScanSettle = utc::Seconds(5);

const game::MethodName GetIsMining{LogicMiningComponent, "get_IsMining", 0};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ActiveEffectTimer{LogicModule, "ActiveEffectTimer"};
const game::FieldName ModuleData{LogicModule, "m_data"};
const game::ClassName SetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};
const game::MethodName NewSetMinerProgram{SetMinerProgram, ".ctor", 2};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::MethodName NewActivateModule{ActivateModule, ".ctor", 3};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};

std::string HourMinute(utc::Time time) {
    std::time_t seconds =
        std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(time));
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    char text[16];
    std::strftime(text, sizeof text, "%H:%M", &parts);
    return text;
}

double Random() {
    static std::mt19937_64 random{std::random_device{}()};
    return std::uniform_real_distribution<double>(0, 1)(random);
}

game::Refs Miners(Object *system, int64_t playerId) {
    game::Refs miners;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == playerId && Component(ship, LogicMiningComponent) && !AtWhiteStarScanner(system, ship))
            miners.push_back(ship);
    }
    return miners;
}

bool AnyMinerBusy(Object *system, int64_t playerId) {
    auto miners = Miners(system, playerId);
    return std::any_of(miners.begin(), miners.end(), [](Object *miner) { return mining::MinerBusy(miner); });
}

std::string ModuleName(Object *module) { return NameOfData(ModuleData.Read<Object *>(module)).value_or(""); }

// Handles for a plan's objects, held while the visit uses them.
struct HeldOrder {
    std::shared_ptr<game::Handle> miner;
    std::vector<std::shared_ptr<game::Handle>> sectors;
};
std::vector<HeldOrder> Hold(const std::vector<mining::Order> &orders) {
    std::vector<HeldOrder> held;
    for (const auto &[miner, sectors] : orders) {
        HeldOrder order{std::make_shared<game::Handle>(miner), {}};
        for (Object *sector : sectors) order.sectors.push_back(std::make_shared<game::Handle>(sector));
        held.push_back(std::move(order));
    }
    return held;
}
std::vector<mining::Order> Orders(const std::vector<HeldOrder> &held) {
    std::vector<mining::Order> orders;
    for (const HeldOrder &order : held) {
        game::Refs sectors;
        for (const auto &sector : order.sectors) sectors.push_back(sector->Get());
        orders.emplace_back(order.miner->Get(), sectors);
    }
    return orders;
}
using HeldPairs = std::vector<std::pair<std::shared_ptr<game::Handle>, std::shared_ptr<game::Handle>>>;
HeldPairs Hold(const std::vector<mining::Pair> &pairs) {
    HeldPairs held;
    for (const auto &[a, b] : pairs)
        held.emplace_back(std::make_shared<game::Handle>(a), std::make_shared<game::Handle>(b));
    return held;
}

// One visit. Returns the reason its connection ended before it left, or none.
std::optional<int> MineVisit(const std::string &state, const std::string &outFolder, int number, bool once, bool dryRun,
                             bool mining, bool shipments, Callbacks &callbacks) {
    Ticks visitLimit = once ? OnceVisitLimit : MineVisitLimit;
    callbacks.Reset();
    game::Handle app(NewApp(state));
    game::Handle accounts(NewAccounts(state));
    CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!HasAccount(accounts.Get())) {
        log::Line((fs::path(state) / "login.info").string() + " holds no account the client can read");
        return 1;
    }
    std::string tables = KeepTables(state, outFolder);
    Session session(
        (fs::path(outFolder) / ("session-" + UtcNow("%Y%m%d-%H%M%S") + "-mine-" + std::to_string(number))).string());
    session.Note(std::string("watcher mining visit") + (dryRun ? ", dry run" : "") + (mining ? "" : ", no mining") +
                 (shipments ? "" : ", no shipments") + "; data tables in " + tables);
    tap::Begin(&session, Password(accounts.Get()));
    home_live::Begin(
        app.Get(), outFolder,
        std::string("mining job") + (dryRun ? ", dry run" : "") + "; " + fs::path(session.Folder()).filename().string(),
        session.Folder());
    log::Line("connecting; recording to " + session.Folder());
    ConnectAndLogIn(app.Get(), accounts.Get(), callbacks);

    Object *appObject = app.Get();
    mining::Send send = [appObject](Object *command) { return SendCommand(appObject, command); };
    Ticker ticker(appObject);
    Ticks lookAround = pace::HumanPause(LookAround);
    std::optional<Ticks> settledAt;
    HomeVisit homeVisit;
    Ticks mineActAt = Ticks::max();
    std::optional<Ticks> leaveAt;
    Ticks boostUntil{0};
    std::optional<std::vector<HeldOrder>> orders;
    std::set<int> boosted;
    // What each order should bring about, by when: a problem is logged when it has not (outcomes logs whether the game
    // ran the command; this checks it did what it was for).
    mining::Expectations expected;
    size_t given = 0;
    std::unique_ptr<ShipmentDuty> shipping =
        shipments ? std::make_unique<ShipmentDuty>(send, dryRun, once, true, drones.load()) : nullptr;
    activeShipping = shipping.get();
    std::optional<Ticks> minersIdleSince;
    // Since when every Miner has been idle after its program, and whether planning again found nothing more to mine.
    std::optional<Ticks> programsDoneSince;
    bool noMorePrograms = false;
    // A Miner was given a program this visit or was at work when it began, so it may get another once it is done.
    bool minersWorking = false;
    bool stayingNoted = false;
    ResearchDuty researchDuty(send, dryRun, state);
    HeldPairs wear;
    size_t worn = 0;
    std::optional<HeldPairs> restores;
    size_t restored = 0;
    Ticks restoreAt = Ticks::max();
    std::optional<int> lostReason;
    std::optional<std::string> owedState = state;
    while (!stopping) {
        ticker.Step();
        ::hades::game::Sleep(5ms);
        if (auto reason = callbacks.LostReason()) {
            lostReason = reason;
            break;
        }
        if (callbacks.ReloadRequested()) break;
        Ticks now = std::chrono::duration_cast<Ticks>(ticker.Elapsed());
        if (now > visitLimit) {
            log::Line("the visit ran out of time");
            break;
        }
        Object *system = names::CurrentSolarSystem.Read<Object *>(appObject);
        Object *player = names::LocalPlayer.Read<Object *>(appObject);
        if (!callbacks.LoggedIn() || callbacks.StarsLoaded() == 0 || !system || !player) continue;
        if (homeVisit.Underway(appObject, system, player, ticker.Elapsed())) {
            settledAt.reset();
            continue;
        }
        if (!settledAt) settledAt = now;
        if (now - *settledAt < ScanSettle + lookAround) continue;
        if (names::SolarSystemId.Read<int64_t>(system) != names::HomeSolarSystemId(player)) {
            log::Line("the client is not in its home star");
            break;
        }
        int64_t playerId = names::PlayerId(player);
        for (auto it = expected.begin(); it != expected.end();) {
            if (it->Done()) {
                it = expected.erase(it);
            } else if (now > it->By) {
                log::Line("LOCAL: no sign of " + it->What);
                it = expected.erase(it);
            } else {
                ++it;
            }
        }
        if (!orders) {
            std::vector<mining::Order> planned =
                mining && miningOn ? mining::PlanMining(system, player) : std::vector<mining::Order>{};
            orders = Hold(planned);
            if (mining) {
                game::Refs programmed;
                for (const auto &order : planned) programmed.push_back(order.first);
                wear = Hold(mining::PlanMiningLoadouts(system, player, programmed, owedState, dryRun));
                minersWorking = !planned.empty() || AnyMinerBusy(system, playerId);
            }
            mineActAt = now + pace::HumanPause(BeforeOrder);
            if (shipping) shipping->Begin(now + pace::HumanPause(BeforeOrder));
            boostUntil = now + MiningStartWait;
        }
        // Finished research: collected after a pause once seen, at any time in the visit, the wait to leave included.
        if (research) researchDuty.Step(system, player, now, shipping ? shipping->CreditsOnTheWay() : 0);

        if (leaveAt) {
            // Research that finishes while the visit waits to leave is collected before it goes, waited for up to
            // ResearchLeaveWait past the planned leave.
            bool researchPending = researchDuty.Pending();
            // A restored loadout is waited for until it shows or its expectation runs out.
            std::string restoreSeen = mining::LoadoutSeen(miner_loadout::RedStar);
            bool restorePending = std::any_of(expected.begin(), expected.end(), [&](const mining::Expectation &entry) {
                return entry.What == restoreSeen;
            });
            if (now < *leaveAt || (researchPending && now < *leaveAt + ResearchLeaveWait) || restorePending) continue;
            if (researchPending) log::Line("LOCAL: leaving with finished research still at the research station");
            for (Object *miner : Miners(system, playerId))
                log::Line("leaving; " + mining::DescribeMiner(system, miner));
            break;
        }

        // Mining and shipments go on side by side, each with its own pauses.
        bool miningDone = !mining;
        if (mining && now >= mineActAt) {
            if (worn < wear.size()) {
                auto &[ship, design] = wear[worn++];
                mining::ChangeLoadout(send, system, ship->Get(), design->Get(), miner_loadout::Mining, owedState,
                                      dryRun, now, expected);
                mineActAt = now + pace::HumanPause(BeforeOrder);
            } else if (given < orders->size()) {
                const HeldOrder &order = (*orders)[given++];
                Object *ship = order.miner->Get();
                std::string program;
                std::vector<int> cells;
                for (const auto &held : order.sectors) {
                    Object *sector = held->Get();
                    program += (program.empty() ? "" : ", ") + std::string("hex ") +
                               std::to_string(home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector)));
                    cells.push_back(SectorQ.Read<int>(sector));
                    cells.push_back(SectorR.Read<int>(sector));
                }
                if (dryRun) {
                    log::Line("would program the Miner to mine " + program + " (dry run)");
                } else {
                    log::Line("programming the Miner to mine " + program);
                    game::Handle command(SetMinerProgram.Get().CreateNewInstance());
                    game::Run<void>(NewSetMinerProgram, command.Get(), ship, NewIntList(cells));
                    if (!send(command.Get())) {
                        log::Line("LOCAL: the client would not send the program");
                    } else {
                        int minerId = ObjectId(ship);
                        auto star = std::make_shared<game::Handle>(system);
                        expected.push_back({now + utc::Seconds(60),
                                            [star, minerId] {
                                                Object *miner = Ship(star->Get(), minerId);
                                                return miner && mining::MinerBusy(miner);
                                            },
                                            "the Miner setting off on its program within 60 s"});
                    }
                }
                mineActAt = now + pace::HumanPause(BeforeOrder);
                boostUntil = now + MiningStartWait;
            } else {
                // Boosting: a mining Miner with its speed module ready gets it now; one still flying to its first field
                // is waited for until boostUntil.
                std::vector<mining::Pair> ready = mining::MiningBoosts(system, player, boosted);
                auto next = std::find_if(ready.begin(), ready.end(), [](const mining::Pair &entry) {
                    return game::Run<bool>(GetIsMining, Component(entry.first, LogicMiningComponent));
                });
                if (next != ready.end()) {
                    boosted.insert(ObjectId(next->first));
                    std::string name = ModuleName(next->second);
                    if (dryRun) {
                        log::Line("would activate " + name + " on the Miner (dry run)");
                    } else {
                        log::Line("activating " + name + " on the Miner");
                        game::Handle command(ActivateModule.Get().CreateNewInstance());
                        game::Run<void>(NewActivateModule, command.Get(), next->first, next->second, (Object *)nullptr);
                        if (!send(command.Get())) {
                            log::Line("LOCAL: the client would not send " + name);
                        } else {
                            auto module = std::make_shared<game::Handle>(next->second);
                            expected.push_back({now + utc::Seconds(30),
                                                [module] { return ActiveEffectTimer.Read<int>(module->Get()) > 0; },
                                                name + " running within 30 s"});
                        }
                    }
                    mineActAt = now + pace::HumanPause(BeforeOrder);
                } else {
                    bool minersIdle = !AnyMinerBusy(system, playerId);
                    if (!dryRun && minersWorking && minersIdle && !noMorePrograms && miningOn) {
                        if (!programsDoneSince) programsDoneSince = now;
                        if (now - *programsDoneSince >= MinerIdleBefore) {
                            programsDoneSince.reset();
                            std::vector<mining::Order> more = mining::MorePrograms(system, player, Orders(*orders));
                            if (more.empty()) {
                                noMorePrograms = true;
                            } else {
                                orders = Hold(more);
                                given = 0;
                                game::Refs programmed;
                                for (const auto &order : more) {
                                    boosted.erase(ObjectId(order.first));
                                    programmed.push_back(order.first);
                                }
                                wear = Hold(mining::PlanMiningLoadouts(system, player, programmed, owedState, dryRun));
                                worn = 0;
                                mineActAt = now + pace::HumanPause(BeforeOrder);
                            }
                        }
                        miningDone = noMorePrograms;
                    } else {
                        if (!minersIdle) programsDoneSince.reset();
                        miningDone =
                            dryRun ||
                            std::none_of(ready.begin(), ready.end(),
                                         [](const mining::Pair &entry) { return mining::MinerBusy(entry.first); }) ||
                            now >= boostUntil;
                    }
                }
            }
        }

        if (shipping) shipping->Step(system, player, now, researchDuty.CreditsOnTheWay());
        bool shipmentsDone = !shipping || shipping->Done();
        if (!miningDone || !shipmentsDone) continue;
        if (AnyMinerBusy(system, playerId) && !dryRun) {
            minersIdleSince.reset();
            if (!stayingNoted) {
                log::Line("staying while the Miner works through its program");
                stayingNoted = true;
            }
            continue;
        }
        if (!minersIdleSince) minersIdleSince = now;
        if (now - *minersIdleSince < MinerIdleBefore && !dryRun) continue;
        if (!restores) {
            restores = Hold(mining::PlanRestoredLoadouts(system, player, state, dryRun));
            restoreAt = now + pace::HumanPause(BeforeOrder);
        }
        if (restored < restores->size()) {
            if (now >= restoreAt) {
                auto &[ship, design] = (*restores)[restored++];
                mining::ChangeLoadout(send, system, ship->Get(), design->Get(), miner_loadout::RedStar, owedState,
                                      dryRun, now, expected);
                restoreAt = now + pace::HumanPause(BeforeOrder);
            }
            continue;
        }
        leaveAt = now + pace::HumanPause(StayAfter);
    }
    // A restore the server ran shows in the star; one it did not stays owed for the next visit.
    if (restores) {
        for (size_t i = 0; i < restored; i++) {
            auto &[ship, design] = (*restores)[i];
            Object *current = names::CurrentSolarSystem.Read<Object *>(appObject);
            Object *miner = current ? Ship(current, ObjectId(ship->Get())) : nullptr;
            if (!dryRun && miner && miner_loadout::Wears(miner, design->Get())) {
                miner_loadout::SetOwed(state, ObjectId(ship->Get()), false);
            }
        }
    }
    for (const auto &expectation : expected) log::Line("LOCAL: the visit ended before seeing " + expectation.What);
    if (!lostReason) {
        Leave(appObject);
    } else {
        ShutDown(appObject);
    }
    if (shipping) shipping->End();
    home_live::End();
    tap::End();
    session.Close();
    activeShipping = nullptr;
    return lostReason;
}

}  // namespace

std::optional<int> MineVisitOnce(const std::string &state, const std::string &outFolder, int number, bool dryRun,
                                 bool mining, bool shipments, Callbacks &callbacks) {
    return MineVisit(state, outFolder, number, false, dryRun, mining, shipments, callbacks);
}

int Mine(const std::string &state, const std::string &outFolder, int everyMinutes, int jitterMinutes, bool once,
         bool dryRun, bool mining, bool shipments, int firstInMinutes, Callbacks &callbacks) {
    std::string loginInfo = (fs::path(state) / "login.info").string();
    if (!fs::exists(loginInfo)) {
        log::Line(loginInfo + " is missing: link an account first");
        return 1;
    }
    // --first-in: the first visit later than now, such as after the account was opened on the phone.
    if (firstInMinutes > 0) {
        log::Line(
            "first visit in " + std::to_string(firstInMinutes) + " min, at " +
            HourMinute(utc::Now() + std::chrono::duration_cast<utc::Time::duration>(utc::Minutes(firstInMinutes))) +
            "Z");
        Wait(Seconds(firstInMinutes * 60.0));
    }
    for (int number = 1; !stopping; number++) {
        std::optional<int> reason = MineVisit(state, outFolder, number, once, dryRun, mining, shipments, callbacks);
        if (stopping) break;
        if (!reason && callbacks.ReloadRequested()) {
            log::Line("connecting again with the server's data tables");
            continue;
        }
        if (IsRefusal(reason)) {
            log::Line("stopping: " + Describe(reason));
            return 1;
        }
        if (once || dryRun) break;
        double minutes = reason == 103 ? std::chrono::duration<double, std::ratio<60>>(InUseElsewhereWait).count()
                                       : everyMinutes + Random() * jitterMinutes;
        auto at = utc::Now() + std::chrono::duration_cast<utc::Time::duration>(utc::Minutes(minutes));
        log::Line(reason == 103
                      ? "the account was logged in on another device; next visit in " +
                            std::to_string((int64_t)std::round(minutes / 60)) + " h, at " + HourMinute(at) + "Z"
                      : "next visit in " + std::to_string((int64_t)std::round(minutes)) + " min, at " + HourMinute(at) +
                            "Z");
        home_live::Rewrite();
        Wait(Seconds(minutes * 60));
    }
    return 0;
}

}  // namespace hades::pilot::program::parts
