#include "scan_job.hpp"

#include "artifact_brake.hpp"
#include "artifact_trip.hpp"
#include "dotnet_format.hpp"
#include "game_names.hpp"
#include "home_live.hpp"
#include "home_star.hpp"
#include "home_view.hpp"
#include "mining.hpp"
#include "pace.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "replay.hpp"
#include "research_duty.hpp"
#include "session.hpp"
#include "shipment_duty.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"
#include "tap.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <atomic>
#include <memory>
#include <random>
#include <thread>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace hades::pilot::scan {

std::recursive_mutex progressLock;

namespace {

namespace fs = std::filesystem;
namespace parts = program::parts;
using namespace objects;
using namespace std::chrono_literals;
using service::Json;
using utc::Ticks;

// Seconds, as a person takes them, looking over the star after it loads (pace.hpp).
constexpr pace::Range LookAround = pace::LookAround;
// The service's steering span (Service.SteeringSpan): counters either side of the target the levers' room covers.
constexpr int SteeringSpan = 10;

const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::MethodName CreateNewRandom{names::LogicSolarSystem, "CreateNewRandom", 0};
const game::MethodName GetCurrentSubtick{names::LogicSolarSystem, "get_CurrentSubtick", 0};
const game::FieldName OwnerPlayerIdField{names::LogicSolarSystem, "OwnerPlayerId"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanSectorQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanSectorR{LogicSectorScannerComponent, "m_sectorR"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::MethodName FinishSectorReveal{LogicSectorScannerComponent, "FinishSectorReveal", 0};
const game::ClassName UnlockSector{"Logic", "Logic", "LogicUnlockYellowStarSectorCommand"};
const game::MethodName NewUnlockSector{UnlockSector, ".ctor", 2};
const game::MethodName UnlockTime{UnlockSector, "GetUnlockTime", 2};
const game::MethodName UnlockCost{UnlockSector, "GetCost", 2};
const game::MethodName AvailableScanner{UnlockSector, "GetAvailableScannerToRevealSector", 3};
const game::ClassName SpeedUpUnlock{"Logic", "Logic", "LogicCommandSpeedUpSectorUnlock"};
const game::MethodName NewSpeedUpUnlock{SpeedUpUnlock, ".ctor", 1};
const game::MethodName SpeedUpCost{SpeedUpUnlock, "GetPremiumCurrencyCost", 1};
const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::FieldName ShipmentUid{LogicTransportItem, "ShipmentUID"};
const game::MethodName GetPremiumCurrency{names::LogicHumanPlayer, "get_PremiumCurrency", 0};

Object *SectorAt(Object *system, int q, int r) {
    return game::Run<Object *>(GetSector, HexGrid.Read<Object *>(system), q, r);
}
Object *Scanning(Object *building) { return Component(building, LogicSectorScannerComponent); }
int Subtick(Object *system) { return game::Run<int>(GetCurrentSubtick, system); }

utc::Time After(double seconds) { return utc::AddSeconds(utc::Now(), seconds); }

std::string IsoSeconds(utc::Time time) {
    std::string text = utc::Iso(time).substr(0, 19);
    return text + "Z";
}

std::string WantText(const std::optional<std::string> &want) { return want ? ", wanting " + WantLabel(*want) : ""; }

double Random() {
    static std::mt19937_64 random{std::random_device{}()};
    return std::uniform_real_distribution<double>(0, 1)(random);
}

// Any work on a copy of the star, on a thread of its own below the client's priority (ScanJob.Aside). Dropped, it is
// stopped at the copy's next tick and waited for (scan::PlanStopped), so no work outlives the login that started it.
template <typename T>
class Aside {
public:
    template <typename F>
    explicit Aside(F make) : stop_(std::make_shared<std::atomic<bool>>(false)) {
        auto promise = std::make_shared<std::promise<T>>();
        result_ = promise->get_future();
        game::GameThread([promise, stop = stop_, make = std::move(make)]() mutable {
            setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
            scan::SetPlanStop(stop.get());
            try {
                promise->set_value(make());
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
            scan::SetPlanStop(nullptr);
        }).detach();
    }
    Aside(const Aside &) = delete;
    Aside &operator=(const Aside &) = delete;
    ~Aside() {
        *stop_ = true;
        while (!Completed()) game::Sleep(1ms);
    }
    bool Completed() const { return result_.wait_for(0s) == std::future_status::ready; }
    // Throws what the work threw. Waits as the layer waits (game::Sleep), not blocked in native code.
    T Get() {
        while (!Completed()) game::Sleep(1ms);
        return result_.get();
    }

private:
    std::shared_ptr<std::atomic<bool>> stop_;
    std::future<T> result_;
};

// The latest plan for the viewer's preview (home_live::PlannedScan), kept while the scan goes on, logins and the
// phone's turns included; whoever ends the scan clears it (the service, or the scan command).
void NotePlanned(int hex, const ScanProgress &progress, bool started) {
    if (!progress.PlannedCounter) {
        home_live::SetPlannedScan(std::nullopt);
        return;
    }
    home_live::SetPlannedScan(scan_preview::Planned{hex, *progress.PlannedCounter, progress.FinishAt, started});
}

Braking BrakingFor(const ScanProgress &progress, Object *player) {
    if (!progress.Brake) return std::nullopt;
    return std::pair{*progress.Brake, player};
}

std::string TowardText(const std::optional<std::string> &label) { return label ? ", toward " + *label : ""; }

// One login of the scan job. Returns the reason its connection ended before it left, or none, and the job's result
// when the scan is over, or none to log in again.
std::pair<std::optional<int>, std::optional<int>> ScanConnection(const std::string &state, const std::string &outFolder,
                                                                 int number, const ScanRequest &request,
                                                                 ScanProgress &progress, Callbacks &callbacks) {
    int hex = request.Hex;
    scan::Hex target = request.Target;
    const auto &want = request.Want;
    const auto &towardPlanet = request.TowardPlanet;
    const auto &towardCells = request.TowardCells;
    const auto &towardLabel = request.TowardLabel;
    int waitMinutes = request.WaitMinutes;
    int maxCrystals = request.MaxCrystals;
    bool dryRun = request.DryRun;
    std::optional<int> wantCounter = request.WantCounter;
    bool face = request.Face;
    std::optional<Vector2> towardPoint;

    callbacks.Reset();
    game::Handle appHandle(parts::NewApp(state));
    game::Handle accounts(parts::NewAccounts(state));
    parts::CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!parts::HasAccount(accounts.Get())) {
        log::Line((fs::path(state) / "login.info").string() + " holds no account the client can read");
        return {std::nullopt, 1};
    }
    Object *app = appHandle.Get();
    std::string tables = parts::KeepTables(state, outFolder);
    Session session(
        (fs::path(outFolder) / ("session-" + parts::UtcNow("%Y%m%d-%H%M%S") + "-scan-" + std::to_string(number)))
            .string());
    session.Note("watcher scan of hex " + std::to_string(hex) + WantText(want) + TowardText(towardLabel) +
                 ", waiting up to " + std::to_string(waitMinutes) + " min, up to " + std::to_string(maxCrystals) +
                 " crystals" + (request.Mining ? ", the Miner kept at work" : "") + (dryRun ? ", dry run" : "") +
                 "; data tables in " + tables);
    tap::Begin(&session, parts::Password(accounts.Get()));
    home_live::Begin(app, outFolder,
                     "scan job: hex " + std::to_string(hex) + WantText(want) + TowardText(towardLabel) +
                         (dryRun ? ", dry run" : "") + "; " + fs::path(session.Folder()).filename().string(),
                     session.Folder());
    log::Line("connecting; recording to " + session.Folder());
    parts::ConnectAndLogIn(app, accounts.Get(), callbacks);

    auto send = [app](Object *command) { return parts::SendCommand(app, command); };
    parts::Ticker ticker(app);
    auto elapsed = [&] { return std::chrono::duration_cast<Ticks>(ticker.Elapsed()); };
    std::optional<Ticks> settledAt, startSentAt, speedUpSentAt;
    parts::HomeVisit homeVisit;
    std::optional<ScanPlan> plan;
    // The plan the check before the start agreed with, and the plan already caught off its counter, by plan number.
    int checkedPlan = -1;
    int surprisedPlan = -1;
    // Counts each plan taken, so the checks above can tell plans apart as the C# compared references.
    int planIdentity = 0;
    Ticks wantReplanAt{0};
    int waitingOn = 0;
    std::set<int> notedElsewhere;
    std::optional<int> alongsideHex = request.Alongside;
    std::optional<scan::Hex> alongside = alongsideHex ? home_star::Cell(*alongsideHex) : std::nullopt;
    bool alongsideDone = !alongside;
    std::optional<Ticks> alongsideSentAt;
    Ticks alongsideCheckAt{0};
    std::optional<std::string> alongsideHeld;
    std::optional<int> result = 1;
    std::optional<int> lostReason;
    // Shipment runs share this login, since the account holds one at a time. Logged in, they leave the counter alone:
    // every shipment timer rolls it whether its holder is full or not.
    std::unique_ptr<ShipmentDuty> shipping =
        request.Shipments
            ? std::make_unique<ShipmentDuty>(send, dryRun, true, !request.AllowPlanetArtifacts, parts::drones.load())
            : nullptr;
    parts::activeShipping = shipping.get();
    if (shipping) shipping->Begin(pace::HumanPause(LookAround));
    ResearchDuty research(send, dryRun, state);
    // --mining yes: the Miner kept at work until the reveal, as every plan below forecasts it. A dry run forecasts the
    // same and sends nothing.
    std::unique_ptr<mining::MiningDuty> mining =
        request.Mining && !dryRun ? std::make_unique<mining::MiningDuty>(send, state) : nullptr;
    std::optional<int> revealedResult;
    bool artifactsNoted = false;
    // Why the artifacts on the account's planets and moons hold the start back, as last logged; none while they do not.
    std::optional<std::string> startHeldBy;
    bool scannerWaitNoted = false;
    std::unique_ptr<artifact_brake::Duty> brakeDuty;
    // A plan being made on its own thread, from a copy of the star taken when it began.
    std::unique_ptr<Aside<ScanPlan>> planning;
    std::optional<Ticks> startRefusedAt;
    Ticks startRetryAt{0};
    // --mining yes steering to a counter: the asteroid fields last seen, and whether one has been mined out since the
    // last plan began, which adds a roll to come and so may let the Miner stop (PlanMinedTo).
    std::optional<std::set<int>> fieldIds;
    int fieldsCheckedAt = 0;
    bool fieldMinedOut = false;
    std::optional<bool> minerAtWork;
    // Surprises hold the Miner stopped (RollFreeze); whether a hold has just ended, which brings a fresh plan.
    RollFreeze freeze;
    bool freezeOver = false;
    // Artifacts waiting on the account's holders, last counted, and whether one has come or gone since the last plan
    // began. The brake's own artifacts are not counted: it parks them on planets as its plan says.
    int holderArtifacts = -1;
    bool artifactsMoved = false;
    FetchHold fetchHold;
    PlanWait planWait;
    bool startHeldNoted = false;
    // A brake the last plan called for, put off while a shipment run flies; the job plans again once the run is over.
    bool brakeAfterRun = false;
    // The levers' room being worked out aside, the plan it is for (counted from 1 by planNumber), and when it is due.
    std::unique_ptr<Aside<std::vector<LeverOption>>> rooming;
    int planNumber = 0;
    int roomFor = 0;
    utc::Time roomAt{};
    auto takePlan = [&](ScanPlan made) {
        plan = std::move(made);
        planIdentity++;
    };
    while (!parts::stopping) {
        ticker.Step();
        ::hades::game::Sleep(5ms);
        ::hades::game::LockGuard progressGuard(progressLock);
        if (auto reason = callbacks.LostReason()) {
            lostReason = reason;
            result.reset();
            break;
        }
        if (callbacks.ReloadRequested()) {
            result.reset();
            break;
        }
        Object *system = names::CurrentSolarSystem.Read<Object *>(app);
        Object *player = names::LocalPlayer.Read<Object *>(app);
        if (!callbacks.LoggedIn() || callbacks.StarsLoaded() == 0 || !system || !player) continue;
        if (homeVisit.Underway(app, system, player, elapsed())) {
            settledAt.reset();
            continue;
        }
        if (!settledAt) settledAt = elapsed();
        if (elapsed() - *settledAt < ScanSettle) continue;
        if (names::SolarSystemId.Read<int64_t>(system) != names::HomeSolarSystemId(player)) {
            log::Line("the client is not in its home star");
            break;
        }
        int64_t playerId = names::PlayerId(player);
        if (shipping) {
            shipping->Step(system, player, elapsed(), research.CreditsOnTheWay());
            if (shipping->Done() && !revealedResult) {
                double minutes = parts::DefaultMineEveryMinutes + Random() * parts::DefaultMineJitterMinutes;
                log::Line("next shipment check in " + dotnet::Whole(minutes) + " min, at " +
                          utc::HourMinute(After(minutes * 60)) + "Z");
                shipping->Begin(elapsed() + utc::Minutes(minutes));
            }
        }
        if (parts::research) research.Step(system, player, elapsed(), shipping ? shipping->CreditsOnTheWay() : 0);
        home_live::SetSpeedingUp(mining && mining->More() && !revealedResult);
        progress.Credits = StoredCredits(player);
        progress.Crystals = game::Run<int>(GetPremiumCurrency, player);
        // A brake under way, from this login or kept from an earlier one (StartBrake): carried out, and the plan made
        // again whenever the artifact goes onto the planet or comes off it.
        if (!progress.Brake) progress.Brake = LoadBrake(state);
        if (progress.Brake && !dryRun) {
            shipment_plan::reserved::Add(progress.Brake->TransportId);
            if (!brakeDuty) {
                brakeDuty = std::make_unique<artifact_brake::Duty>(
                    *progress.Brake, send, [] { return pace::HumanPause(pace::BeforeOrder); },
                    [](const std::string &line) { log::Line(line); });
            }
            brakeDuty->Step(system, playerId, elapsed(), utc::Now());
            if (brakeDuty->Changed()) {
                plan.reset();
                planning.reset();
            }
            if (brakeDuty->Done()) {
                EndBrake(state, progress);
                brakeDuty.reset();
                plan.reset();
                planning.reset();
            }
        }
        if (!revealedResult && mining) mining->Step(system, player, elapsed());
        if (towardPlanet && !towardPoint) {
            // "star" aims at the star at the middle of the map, such as the edge of a ring 1 hex that faces it.
            towardPoint = *towardPlanet == "star" ? std::optional(Vector2{0, 0})
                                                  : home_star::PlanetPosition(system, *towardPlanet);
            if (!towardPoint) {
                log::Line("the star has no " + *towardPlanet + " to aim at");
                result = 2;
                break;
            }
        }
        if (!towardCells.empty() && !towardPoint) {
            towardPoint = home_star::Toward(system, target.first, target.second, towardCells);
            if (!towardPoint) {
                std::string joined;
                for (const std::string &item : *request.Toward) joined += (joined.empty() ? "" : " and ") + item;
                log::Line("hexes " + joined + " and hex " + std::to_string(hex) + " do not share a corner");
                result = 2;
                break;
            }
        }
        Object *sector = SectorAt(system, target.first, target.second);
        if (SectorDataIndex.Read<int>(sector) >= 0) {
            if (!revealedResult) {
                std::string revealed = home_star::Revealed(system, target.first, target.second);
                if (!progress.Planned) {
                    log::Line("hex " + std::to_string(hex) + " is explored already: " + revealed);
                    break;
                }
                log::Line("hex " + std::to_string(hex) + " became: " + revealed);
                log::Line("planned:          " + *progress.Planned);
                log::Line(revealed == *progress.Planned ? "as planned" : "NOT as planned");
                progress.Unreachable = revealed == *progress.Planned
                                           ? std::nullopt
                                           : std::optional("hex " + std::to_string(hex) + " became " + revealed +
                                                           ", not the planned " + *progress.Planned);
                revealedResult = revealed == *progress.Planned ? 0 : 3;
                progress.Revealed = true;
                if (shipping) {
                    shipping->Finish();
                    if (shipping->Flying()) log::Line("staying until the shipment run is over");
                }
            }
            // Leaving mid-run would leave a transport partway through its route, and leaving mid-brake the strategic
            // artifact on its planet.
            if ((shipping && shipping->Flying()) || progress.Brake) continue;
            result = revealedResult;
            break;
        }

        game::Refs scanning = home_star::ScannersScanning(system);
        Object *scanner = nullptr;
        for (Object *building : scanning) {
            Object *scan = Scanning(building);
            if (ScanSectorQ.Read<int>(scan) == target.first && ScanSectorR.Read<int>(scan) == target.second) {
                scanner = building;
                break;
            }
        }
        int counter = home_star::Counter(system);
        int now = Subtick(system);
        std::optional<int> steerTarget = wantCounter ? wantCounter : progress.TargetCounter;
        if (mining && mining->More() && steerTarget && (!fieldIds || now - fieldsCheckedAt >= TicksPerSecond())) {
            fieldsCheckedAt = now;
            std::set<int> ids = FieldIds(system);
            if (fieldIds) {
                fieldMinedOut |=
                    std::any_of(fieldIds->begin(), fieldIds->end(), [&](int id) { return !ids.count(id); });
            }
            fieldIds = ids;
        }
        int waitingNow = 0;
        for (const auto &[holder, item] : artifact_trip::OnHolders(system, playerId)) {
            int uid = ShipmentUid.Read<int>(item);
            bool parked = progress.Brake &&
                          std::any_of(progress.Brake->Parks.begin(), progress.Brake->Parks.end(),
                                      [&](const artifact_brake::Park &park) { return park.ArtifactUid == uid; });
            if (!parked) waitingNow++;
        }
        if (holderArtifacts >= 0 && waitingNow != holderArtifacts &&
            (waitingNow > holderArtifacts || !(shipping && shipping->Flying()))) {
            // The job never puts an artifact other than the strategic one on a holder, and takes one off only on a
            // trip.
            freeze.Surprise(waitingNow > holderArtifacts
                                ? "an artifact came to a planet or moon"
                                : "an artifact left a planet or moon with no trip of the job's",
                            utc::Now(), mining.get());
        }
        if (plan && planIdentity != surprisedPlan && counter != plan->ExpectedCounter(now)) {
            surprisedPlan = planIdentity;
            freeze.Surprise("the counter is " + std::to_string(counter) + " where the plan had " +
                                std::to_string(plan->ExpectedCounter(now)),
                            utc::Now(), mining.get());
        }
        freezeOver |= freeze.Ended(utc::Now());
        progress.FreezeWhy = freeze.Why();
        progress.FrozenUntil = freeze.Until();
        artifactsMoved |= holderArtifacts >= 0 && waitingNow != holderArtifacts;
        holderArtifacts = waitingNow;
        bool fetchFirst = !dryRun && fetchHold.Step(system, player, shipping.get(), utc::Now());
        if (!alongsideDone && !dryRun && elapsed() >= alongsideCheckAt) {
            alongsideCheckAt = elapsed() + AlongsideCheckEvery;
            scan::Hex beside = *alongside;
            Object *besideSector = SectorAt(system, beside.first, beside.second);
            bool besideRunning = std::any_of(scanning.begin(), scanning.end(), [&](Object *building) {
                Object *other = Scanning(building);
                return other && ScanSectorQ.Read<int>(other) == beside.first &&
                       ScanSectorR.Read<int>(other) == beside.second;
            });
            std::string besideText = std::to_string(*alongsideHex);
            if (SectorDataIndex.Read<int>(besideSector) >= 0 || besideRunning) {
                log::Line(alongsideSentAt
                              ? "the scan of hex " + besideText + " has started alongside"
                              : "hex " + besideText + " is " + (besideRunning ? "being scanned" : "explored") +
                                    " already; nothing to start alongside");
                alongsideDone = true;
                progress.AlongsideHeld.reset();
            } else if (alongsideSentAt) {
                if (elapsed() - *alongsideSentAt > CommandWait) {
                    log::Line("the scan of hex " + besideText + " did not start; trying again");
                    alongsideSentAt.reset();
                }
            } else {
                std::optional<int> ownFinish;
                if (plan && plan->Chosen) ownFinish = plan->Tick + plan->Chosen->FinishTick - Subtick(system);
                std::optional<std::string> chosenResult =
                    plan && plan->Chosen ? std::optional(plan->Chosen->Result) : std::nullopt;
                auto [besideScanner, held] = AlongsideStart(system, player, beside, target, chosenResult, ownFinish,
                                                            scanner != nullptr, progress.ScanCost);
                if (held) {
                    if (held != alongsideHeld) {
                        log::Line("not starting the scan of hex " + besideText + " alongside yet: " + *held);
                        alongsideHeld = held;
                    }
                    progress.AlongsideHeld = "the scan of hex " + besideText + " cannot start alongside yet: " + *held;
                } else {
                    int revealSeconds = game::RunStatic<int>(UnlockTime, besideSector, system);
                    log::Line("starting the scan of hex " + besideText + " alongside, with the scanner in hex " +
                              std::to_string(HexAt(system, Position(besideScanner))) + ": it reveals at " +
                              utc::DayHourMinute(After(revealSeconds)) + "Z, after this scan's planned finish at " +
                              utc::DayHourMinute(After(*ownFinish / (double)TicksPerSecond())) + "Z");
                    game::Handle command(UnlockSector.Get().CreateNewInstance());
                    game::Run<void>(NewUnlockSector, command.Get(), besideSector, besideScanner);
                    if (send(command.Get())) {
                        alongsideSentAt = elapsed();
                    } else {
                        log::Line("the client refused the start of hex " + besideText + "'s scan; trying again");
                    }
                    progress.AlongsideHeld.reset();
                }
            }
        }
        if (!scanner) {
            Object *busy = BusyScannerNextTo(system, playerId, sector);
            if (!busy) {
                for (Object *building : scanning) {
                    Object *elsewhere = Scanning(building);
                    int elsewhereHex =
                        home_star::Number(ScanSectorQ.Read<int>(elsewhere), ScanSectorR.Read<int>(elsewhere));
                    if (notedElsewhere.insert(elsewhereHex).second) {
                        log::Line(
                            "the scan of hex " + std::to_string(elsewhereHex) +
                            " runs with a scanner not next to hex " + std::to_string(hex) + ", revealing at " +
                            utc::HourMinute(After(TicksForScout.Read<int>(elsewhere) / (double)TicksPerSecond())) +
                            "Z; this scan plans only finishes before then");
                    }
                }
            }
            if (busy) {
                Object *other = Scanning(busy);
                int otherHex = home_star::Number(ScanSectorQ.Read<int>(other), ScanSectorR.Read<int>(other));
                if (waitingOn != otherHex) {
                    log::Line("waiting for the scan of hex " + std::to_string(otherHex) + " to finish (" +
                              std::to_string(TicksForScout.Read<int>(other) / TicksPerSecond()) + " s left)");
                    waitingOn = otherHex;
                }
                if (dryRun) {
                    result = 0;
                    break;
                }
                continue;
            }
            if (startSentAt) {
                if (elapsed() - *startSentAt > CommandWait) {
                    log::Line("the scan did not start");
                    break;
                }
                continue;
            }
            std::optional<std::string> blocked =
                ArtifactsBlockStart(system, player, request.AllowPlanetArtifacts, shipping != nullptr);
            if (blocked && !dryRun) {
                // What holds the start back clears by itself (research frees a station slot, or the player moves the
                // artifact), so the job keeps the scan and waits, with the alert (Unreachable) saying why.
                if (startHeldBy != blocked) {
                    log::Line("not starting the scan yet: " + *blocked);
                    startHeldBy = blocked;
                }
                progress.Unreachable = "the scan cannot start while " + *blocked;
                continue;
            }
            if (startHeldBy) {
                log::Line("the artifacts no longer hold the start back");
                startHeldBy.reset();
                progress.Unreachable.reset();
            }
            if (blocked) {
                if (!artifactsNoted) {
                    log::Line("the scan would not start: " + *blocked);
                    artifactsNoted = true;
                }
            } else if (holderArtifacts > 0 && !request.AllowPlanetArtifacts && !artifactsNoted) {
                log::Line(std::to_string(holderArtifacts) + " artifact" + (holderArtifacts == 1 ? " waits" : "s wait") +
                          " on the account's planets or moons; trips take " + (holderArtifacts == 1 ? "it" : "them") +
                          " to the research station before the scan starts");
                artifactsNoted = true;
            }
            Object *idle = game::RunStatic<Object *>(AvailableScanner, system, playerId, sector);
            // A scanner next to the hex still being built: planned now, started once it is done.
            int readyTicks = 0;
            if (!idle) {
                if (auto building = ScannerBeingBuilt(system, playerId, sector)) {
                    auto [buildingObject, buildSeconds] = *building;
                    if (!scannerWaitNoted) {
                        log::Line("the scanner next to hex " + std::to_string(hex) + " is done in " +
                                  std::to_string(buildSeconds / 60) + " min, at " +
                                  utc::HourMinute(After(buildSeconds)) + "Z; no start before then");
                        scannerWaitNoted = true;
                    }
                    idle = buildingObject;
                    readyTicks = (buildSeconds + 1) * TicksPerSecond();
                }
            }
            if (!idle) {
                log::Line("no idle scanner next to hex " + std::to_string(hex));
                break;
            }
            if (wantCounter && counter > *wantCounter) {
                log::Line("the counter is " + std::to_string(counter) + ", past " + std::to_string(*wantCounter) +
                          ": that finish can no longer come");
                progress.Unreachable =
                    "the counter is " + std::to_string(counter) + ", past the wanted " + std::to_string(*wantCounter);
                break;
            }
            bool planDue = !plan || plan->Started || counter != plan->ExpectedCounter(now) || fieldMinedOut ||
                           artifactsMoved || freezeOver;
            bool workFirst = planWait.Hold(planDue, plan.has_value() && shipping && shipping->Busy(), utc::Now());
            if (planDue) {
                // A plan begun before the wait reads a star the work or the trip has since changed.
                if (fetchFirst || workFirst) {
                    planning.reset();
                    continue;
                }
                if (!planning) {
                    if (plan) {
                        log::Line(counter != plan->ExpectedCounter(now)
                                      ? "the counter is " + std::to_string(counter) + " where the plan had " +
                                            std::to_string(plan->ExpectedCounter(now)) + "; planning again"
                                  : artifactsMoved ? "an artifact came to or left a planet or moon, which changes its "
                                                     "planet's rolls; planning again"
                                  : freezeOver
                                      ? "the surprise hold is over; planning again"
                                      : "an asteroid was mined out; planning again to see whether the Miner can stop");
                    }
                    fieldMinedOut = false;
                    artifactsMoved = false;
                    freezeOver = false;
                    auto [scanTicks, scanCost] = ScanTimeAndCost(system, sector, readyTicks > 0 ? idle : nullptr);
                    progress.ScanCost = scanCost;
                    log::Line("planning the scan of hex " + std::to_string(hex) + " with the scanner in hex " +
                              std::to_string(HexAt(system, Position(idle))) + ", for " + std::to_string(scanCost) +
                              " credits and " + dotnet::Format(scanTicks / TicksPerSecond() / 3600.0, 1, true) + " h");
                    plan.reset();
                    auto snapshot = std::make_shared<game::Handle>(home_star::Copy(system));
                    auto planScanner = std::make_shared<game::Handle>(idle);
                    auto planPlayer = std::make_shared<game::Handle>(player);
                    int readyAt = readyTicks;
                    Braking braking = BrakingFor(progress, player);
                    std::optional<std::string> candidates;
                    if (dryRun)
                        candidates =
                            (fs::path(outFolder) / "candidates" / fs::path(session.Folder()).filename()).string();
                    std::optional<Vector2> aim = towardPoint;
                    planning = std::make_unique<Aside<ScanPlan>>([=]() {
                        ScanPlan made = PlanMinedTo(request.Mining ? wantCounter : std::nullopt, [&](bool keepMining) {
                            return PlanScanFinish(snapshot->Get(), planScanner->Get(), target, false, scanTicks,
                                                  waitMinutes * 60 * TicksPerSecond(), maxCrystals, want, aim,
                                                  wantCounter, std::nullopt, std::nullopt, face,
                                                  request.Mining ? planPlayer->Get() : nullptr, readyAt, braking,
                                                  keepMining, request.Smile);
                        });
                        LogPlan(made, towardLabel);
                        if (candidates) {
                            LogExtraRolls(snapshot->Get(), planScanner->Get(), target, made, aim, towardLabel);
                            int shown = request.Candidates > 0 ? request.Candidates : CandidatesShown;
                            WriteCandidates(snapshot->Get(), planPlayer->Get(), planScanner->Get(), target, made, face,
                                            *candidates, shown);
                            log::Line("the best " + std::to_string(std::min<int>(shown, (int)made.Options.size())) +
                                      " finishes are written in " + *candidates);
                        }
                        return made;
                    });
                    continue;
                }
                if (!planning->Completed()) continue;
                takePlan(planning->Get());
                planning.reset();
                minerAtWork = SteerMiner(request.Mining, *plan, mining.get(), minerAtWork, wantCounter, freeze);
                progress.Note(*plan, now);
                NotePlanned(hex, progress, false);
                progress.Planned = plan->Chosen ? std::optional(plan->Chosen->Result) : std::nullopt;
                progress.PlannedDistance = plan->Chosen ? plan->Chosen->Distance : std::nullopt;
                progress.PlannedCrystals = plan->Chosen ? plan->Chosen->Crystals : 0;
                progress.Unreachable = !plan->Chosen && !plan->MiningToTarget && wantCounter &&
                                               WindowClosesBeforeAFinish(*plan, *wantCounter)
                                           ? std::optional("counter " + std::to_string(*wantCounter) +
                                                           " comes and goes before a scan started now could finish, "
                                                           "and no speed-up within the crystals allowed reaches it")
                                           : std::nullopt;
                if (!dryRun && !plan->Chosen && (want || wantCounter) &&
                    (!plan->Options.empty() || plan->MiningToTarget)) {
                    // Every --wait window passes the wanted planet by: stay logged in and look again later, when rolls
                    // beyond this plan's reach come within it, or sooner if the counter departs from the plan.
                    wantReplanAt = elapsed() + WantReplanEvery;
                    log::Line(
                        "planning again in " +
                        dotnet::Whole(std::chrono::duration<double>(WantReplanEvery).count() / 60) + " min, at " +
                        utc::HourMinute(utc::Now() + std::chrono::duration_cast<utc::Time::duration>(WantReplanEvery)) +
                        "Z");
                    continue;
                }
                if (dryRun || !plan->Chosen) {
                    result = dryRun ? 0 : 1;
                    break;
                }
                continue;
            }
            if (!plan->Chosen) {
                if (elapsed() >= wantReplanAt) plan.reset();
                continue;
            }
            // Just before the start, a fresh plan from the live star: a change that has not rolled the counter yet (a
            // Miner off the copy's course, say) passes the counter check, and would show only after the start.
            if (checkedPlan != planIdentity && !dryRun &&
                now - plan->Tick >= plan->Chosen->StartTick.value_or(0) - PreStartCheckTicks()) {
                auto began = std::chrono::steady_clock::now();
                // Only as far as the chosen start, so the check tests that finish rather than choosing again from a
                // window that has moved on and may hold another option.
                int toStart = std::max(0, plan->Chosen->StartTick.value_or(0) - (now - plan->Tick)) + MarginTicks();
                ScanPlan fresh = PlanScanFinish(system, idle, target, false,
                                                game::RunStatic<int>(UnlockTime, sector, system) * TicksPerSecond(),
                                                toStart, maxCrystals, want, towardPoint, wantCounter, std::nullopt,
                                                std::nullopt, face, request.Mining ? player : nullptr, readyTicks,
                                                BrakingFor(progress, player), plan->Mining, request.Smile);
                double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
                bool same = fresh.Chosen && fresh.Chosen->Result == plan->Chosen->Result &&
                            std::abs(fresh.Tick + fresh.Chosen->FinishTick - (plan->Tick + plan->Chosen->FinishTick)) <=
                                MarginTicks();
                if (!same) {
                    log::Line("the check before the start (" + dotnet::Format(took, 1, false) +
                              " s) differs from the plan: " +
                              (!fresh.Chosen ? std::string("no result")
                                             : "finish " + std::to_string(fresh.Chosen->FinishTick / TicksPerSecond()) +
                                                   " s from now: " + fresh.Chosen->Result) +
                              "; planning again");
                    plan.reset();
                    continue;
                }
                log::Line("the check before the start (" + dotnet::Format(took, 1, false) + " s) agrees with the plan");
                checkedPlan = planIdentity;
            }
            if (now - plan->Tick < plan->Chosen->StartTick.value_or(0) || elapsed() < startRetryAt) continue;
            // Trips still taking artifacts off the holders: the plan made once they are gone chooses the start.
            if (holderArtifacts > 0 && !request.AllowPlanetArtifacts) {
                if (!startHeldNoted) {
                    log::Line("not starting yet: artifacts still wait on the account's planets or moons");
                    startHeldNoted = true;
                }
                continue;
            }
            // A start the game refuses, such as for want of credits, is tried again every StartRetryEvery while the
            // scan can still finish in the chosen counter's window, since a later start lands later in the same window;
            // past that, it plans again.
            std::optional<int> latestStart;
            if (plan->Chosen->Rolls < (int)plan->RollTicks.size()) {
                latestStart = plan->RollTicks[plan->Chosen->Rolls] - MarginTicks() - plan->ScanTicks;
            }
            if (startRefusedAt && latestStart && now - plan->Tick > *latestStart) {
                log::Line("the scan could not start in time for the planned counter; planning again");
                plan.reset();
                startRefusedAt.reset();
                continue;
            }
            if (!startRefusedAt) log::Line("starting the scan of hex " + std::to_string(hex));
            game::Handle command(UnlockSector.Get().CreateNewInstance());
            game::Run<void>(NewUnlockSector, command.Get(), sector, idle);
            if (!send(command.Get())) {
                if (!startRefusedAt) {
                    int cost = game::RunStatic<int>(UnlockCost, sector, system);
                    std::string credits = std::to_string(StoredCredits(player));
                    log::Line("the game refused to start the scan, with " + credits + " of its " +
                              std::to_string(cost) + " credits; trying again every " +
                              dotnet::Whole(std::chrono::duration<double>(StartRetryEvery).count()) +
                              " s while the planned counter can still come");
                    progress.Unreachable = "the game refuses to start the scan, with " + credits + " of its " +
                                           std::to_string(cost) + " credits";
                    startRefusedAt = elapsed();
                }
                startRetryAt = elapsed() + StartRetryEvery;
                continue;
            }
            if (startRefusedAt) {
                log::Line("the scan started on a later try");
                progress.Unreachable.reset();
                startRefusedAt.reset();
            }
            progress.TargetCounter = progress.PlannedCounter;
            startSentAt = elapsed();
            continue;
        }

        if (speedUpSentAt) {
            if (elapsed() - *speedUpSentAt > CommandWait) {
                log::Line("the speed-up did not finish the scan");
                break;
            }
            continue;
        }
        bool brakeNow = brakeAfterRun && !(shipping && shipping->Flying());
        bool replanDue = !plan || !plan->Started || counter != plan->ExpectedCounter(now) || fieldMinedOut ||
                         artifactsMoved || brakeNow || freezeOver;
        bool waitForWork = planWait.Hold(replanDue, plan.has_value() && shipping && shipping->Busy(), utc::Now());
        bool replanHeld = replanDue && (fetchFirst || waitForWork);
        // While the plan waits (FetchHold, PlanWait), the plan in hand still speeds the scan up while the counter keeps
        // to it; a plan begun before the wait reads a star the work or the trip has since changed.
        if (replanHeld) {
            planning.reset();
            if (!(plan && plan->Started) || counter != plan->ExpectedCounter(now)) continue;
        }
        if (replanDue && !replanHeld) {
            if (!planning) {
                if (plan && plan->Started) {
                    log::Line(counter != plan->ExpectedCounter(now)
                                  ? "the counter is " + std::to_string(counter) + " where the plan had " +
                                        std::to_string(plan->ExpectedCounter(now)) + "; planning again"
                              : artifactsMoved ? "an artifact came to or left a planet or moon, which changes its "
                                                 "planet's rolls; planning again"
                              : fieldMinedOut
                                  ? "an asteroid was mined out; planning again to see whether the Miner can stop"
                              : freezeOver ? "the surprise hold is over; planning again"
                                           : "the shipment run is over; planning again for the brake");
                }
                fieldMinedOut = false;
                artifactsMoved = false;
                brakeAfterRun = false;
                freezeOver = false;
                int remaining = TicksForScout.Read<int>(Scanning(scanner));
                plan.reset();
                auto snapshot = std::make_shared<game::Handle>(home_star::Copy(system));
                auto planScanner = std::make_shared<game::Handle>(scanner);
                auto planPlayer = std::make_shared<game::Handle>(player);
                Braking braking = BrakingFor(progress, player);
                std::optional<double> keepDistance = progress.PlannedDistance;
                std::optional<std::string> keepResult = progress.Planned;
                std::optional<int> steerTo = steerTarget;
                std::optional<Vector2> aim = towardPoint;
                planning = std::make_unique<Aside<ScanPlan>>([=]() {
                    ScanPlan made = PlanMinedTo(request.Mining ? steerTo : std::nullopt, [&](bool keepMining) {
                        return PlanScanFinish(snapshot->Get(), planScanner->Get(), target, true, remaining, 0,
                                              RescueCrystals, want, aim, wantCounter, keepDistance, keepResult, face,
                                              request.Mining ? planPlayer->Get() : nullptr, 0, braking, keepMining,
                                              request.Smile);
                    });
                    LogPlan(made, towardLabel);
                    return made;
                });
                continue;
            }
            if (!planning->Completed()) continue;
            takePlan(planning->Get());
            planning.reset();
            minerAtWork = SteerMiner(request.Mining, *plan, mining.get(), minerAtWork, steerTarget, freeze);
            progress.Note(*plan, now);
            progress.Started = true;
            progress.Levers.clear();
            progress.LeversAt.reset();
            planNumber++;
            roomAt = utc::Time{};
            NotePlanned(hex, progress, true);
            // The result chosen before the start stays the one to keep and to judge the reveal by, whatever a rescue
            // takes.
            if (!progress.Planned && plan->Chosen) progress.Planned = plan->Chosen->Result;
            if (!progress.PlannedDistance && plan->Chosen) progress.PlannedDistance = plan->Chosen->Distance;
            progress.PlannedCrystals = plan->Chosen ? plan->Chosen->Crystals : 0;
            std::optional<std::string> chosenResult = plan->Chosen ? std::optional(plan->Chosen->Result) : std::nullopt;
            progress.Unreachable =
                chosenResult == progress.Planned || plan->MiningToTarget
                    ? std::nullopt
                    : std::optional("the planned result can no longer come; left as it is, hex " + std::to_string(hex) +
                                    " becomes " + chosenResult.value_or("something unplanned"));
            // Ahead of the counter it was started for at the finish: the brake takes the surplus out, for nothing,
            // before any speed-up. Not while the Miner is kept at work, which happens only while the counter falls
            // short without it (PlanMinedTo).
            if (!dryRun && !plan->Mining && !progress.Brake && steerTarget) {
                int brakeTo = *steerTarget;
                int before = (int)std::count_if(plan->RollTicks.begin(), plan->RollTicks.end(),
                                                [&](int roll) { return roll < plan->ScanTicks; });
                int surplus = plan->Counter + before - brakeTo;
                if (surplus > 0 && shipping && shipping->Flying()) {
                    if (!brakeAfterRun) {
                        log::Line("the counter would be " + std::to_string(surplus) + " past " +
                                  std::to_string(brakeTo) +
                                  " at the finish: the brake waits for the shipment run under way");
                    }
                    brakeAfterRun = true;
                } else if (surplus > 0) {
                    if (auto brakePlan = artifact_brake::Choose(system, player, surplus, plan->ScanTicks, utc::Now())) {
                        std::string planets;
                        for (const auto &park : brakePlan->Parks) {
                            planets += (planets.empty() ? "" : ", ") +
                                       ShipmentRun::Describe(system, StaticObject(system, park.PlanetId));
                        }
                        log::Line("the counter would be " + std::to_string(surplus) + " past " +
                                  std::to_string(brakeTo) + " at the finish: braking, " +
                                  (brakePlan->Parks.size() == 1
                                       ? std::string("a level 1 artifact")
                                       : std::to_string(brakePlan->Parks.size()) + " level 1 artifacts") +
                                  " on " + planets + " by " + utc::HourMinute(brakePlan->ParkBy) + "Z until " +
                                  utc::HourMinute(brakePlan->PickupAt) + "Z");
                        StartBrake(state, progress, *brakePlan);
                        plan.reset();
                        continue;
                    }
                }
            }
            if (dryRun || (!plan->Chosen && !plan->MiningToTarget)) {
                result = dryRun ? 0 : 1;
                break;
            }
            continue;
        }
        // The levers' room for the steering signal, worked out aside for each plan and again every RoomRefresh; one
        // worked out for a plan since replaced is dropped.
        if (!dryRun && !rooming && utc::Now() >= roomAt) {
            auto roomStar = std::make_shared<game::Handle>(home_star::Copy(system));
            auto roomPlayer = std::make_shared<game::Handle>(player);
            int roomFinish = TicksForScout.Read<int>(Scanning(scanner));
            int roomCounter = counter;
            std::optional<artifact_brake::Plan> roomBrake = progress.Brake;
            bool roomMining = request.Mining;
            bool roomMinerAtWork = plan->Mining;
            utc::Time roomNow = utc::Now();
            roomFor = planNumber;
            rooming = std::make_unique<Aside<std::vector<LeverOption>>>([=]() {
                return SteerRoom(roomStar->Get(), roomPlayer->Get(), roomFinish, roomCounter, roomBrake, roomMining,
                                 roomMinerAtWork, SteeringSpan, roomNow);
            });
        }
        if (rooming && rooming->Completed()) {
            try {
                std::vector<LeverOption> levers = rooming->Get();
                if (roomFor == planNumber) {
                    progress.Levers = levers;
                    progress.LeversAt = utc::Now();
                    roomAt = utc::Now() + std::chrono::duration_cast<utc::Time::duration>(RoomRefresh);
                }
            } catch (const std::exception &error) {
                log::Line(std::string("LOCAL: the steering room was not worked out: ") + error.what());
                roomAt = utc::Now() + std::chrono::duration_cast<utc::Time::duration>(RoomRefresh);
            }
            rooming.reset();
        }
        // Not while the Miner is kept at work: then the counter falls short at the finish, and finishing sooner takes
        // rolls away.
        if (!plan->Mining && plan->Chosen && !plan->Chosen->LeftAlone && now - plan->Tick >= plan->Chosen->FinishTick) {
            int crystals = game::RunStatic<int>(SpeedUpCost, scanner);
            if (crystals > RescueCrystals) {
                log::Line("the speed-up costs " + std::to_string(crystals) + " crystals, over the budget of " +
                          std::to_string(RescueCrystals) + "; planning again");
                plan.reset();
                continue;
            }
            log::Line("speeding up the scan for " + std::to_string(crystals) + " crystals");
            game::Handle command(SpeedUpUnlock.Get().CreateNewInstance());
            game::Run<void>(NewSpeedUpUnlock, command.Get(), scanner);
            if (!send(command.Get())) {
                log::Line("the speed-up was refused");
                break;
            }
            progress.SpentCrystals += crystals;
            speedUpSentAt = elapsed();
        }
    }
    home_live::SetSpeedingUp(false);
    // Work on star copies stops before the client goes (Aside).
    planning.reset();
    rooming.reset();
    if (!lostReason) {
        parts::Leave(app);
    } else {
        parts::ShutDown(app);
    }
    if (shipping) shipping->End();
    home_live::End();
    tap::End();
    session.Close();
    parts::activeShipping = nullptr;
    return {lostReason, result};
}

}  // namespace

int ScanSector(const std::string &state, const std::string &outFolder, int hex, const std::optional<std::string> &want,
               const std::optional<std::vector<std::string>> &toward, int waitMinutes, int maxCrystals, bool dryRun,
               bool shipments, std::optional<int> wantCounter, bool face, bool allowPlanetArtifacts,
               Callbacks &callbacks, ScanProgress *progress, bool mining, std::optional<int> alongsideHex, bool smile,
               int candidates) {
    std::optional<scan::Hex> target = home_star::Cell(hex);
    if (!target) {
        log::Line("hex " + std::to_string(hex) + " is not in a home star (1 to 36)");
        return 2;
    }
    std::vector<scan::Hex> towardCells;
    std::optional<std::string> towardPlanet;
    int planets = 0;
    for (const std::string &item : toward.value_or(std::vector<std::string>{})) {
        std::optional<int> towardHex = dotnet::ParseInt(item);
        if (!towardHex) {
            towardPlanet = item;
            planets++;
            continue;
        }
        std::optional<scan::Hex> cell = home_star::Cell(*towardHex);
        if (!cell) {
            log::Line("hex " + std::to_string(*towardHex) + " is not in a home star (1 to 36)");
            return 2;
        }
        towardCells.push_back(*cell);
    }
    if ((towardPlanet && !towardCells.empty()) || planets > 1) {
        log::Line("--toward takes hex numbers or one planet type, not both");
        return 2;
    }
    if (maxCrystals > MaxSpeedUpCrystals) {
        log::Line("--max-crystals " + std::to_string(maxCrystals) + " is over the watcher's cap; using " +
                  std::to_string(MaxSpeedUpCrystals));
        maxCrystals = MaxSpeedUpCrystals;
    }
    std::optional<std::string> towardLabel;
    if (toward) {
        if (towardPlanet) {
            towardLabel = towardPlanet;
        } else if (toward->size() == 1) {
            towardLabel = "hex " + (*toward)[0];
        } else if (toward->size() == 2) {
            towardLabel = "the corner with hexes " + (*toward)[0] + " and " + (*toward)[1];
        } else {
            std::string joined;
            for (const std::string &item : *toward) joined += (joined.empty() ? "" : ", ") + item;
            towardLabel = "the middle of hexes " + joined;
        }
    }
    ScanRequest request{hex,         *target,      want,   toward,    towardPlanet, towardCells, towardLabel,
                        waitMinutes, maxCrystals,  dryRun, shipments, wantCounter,  face,        allowPlanetArtifacts,
                        mining,      alongsideHex, smile,  candidates};
    ScanProgress own;
    ScanProgress &kept = progress ? *progress : own;
    // Logins end, at the latest at the server's six hour cut, and a long scan outlives them: like `run`, the job logs
    // in again, and each login plans again from the live star, finding a scan it started still running in it.
    int failures = 0;
    for (int number = 1; !parts::stopping; number++) {
        auto [reason, result] = ScanConnection(state, outFolder, number, request, kept, callbacks);
        if (result) return *result;
        if (parts::stopping) break;
        if (!reason && callbacks.ReloadRequested()) {
            log::Line("connecting again with the server's data tables");
            continue;
        }
        if (program::IsFinal(reason)) {
            log::Line("stopping: " + program::Describe(reason));
            ::hades::game::LockGuard guard(progressLock);
            kept.StopReason = reason;
            return 1;
        }
        failures = callbacks.LoggedIn() ? 0 : failures + 1;
        parts::Seconds wait = program::IsMaintenance(reason)
                                  ? parts::Seconds(300)
                                  : parts::Seconds(std::min(5 * std::pow(2.0, failures), 600.0));
        log::Line("connection ended (" + program::Describe(reason) + "); connecting again in " +
                  dotnet::Format(wait.count(), 7, true) + " s");
        parts::Wait(wait);
    }
    return 1;
}

void WriteCandidates(Object *system, Object *player, Object *scanner, scan::Hex target, const ScanPlan &plan, bool face,
                     const std::string &folder, int count) {
    std::vector<ScanOption> ranked = RankScans(plan.Options, face);
    size_t shown = count > 0 ? (size_t)count : (size_t)CandidatesShown;
    if (ranked.size() > shown) ranked.resize(shown);
    if (ranked.empty()) return;
    fs::create_directories(folder);
    utc::Time planned = utc::Now();
    int64_t written = utc::UnixMilliseconds(utc::Now());
    Object *grid = HexGrid.Read<Object *>(system);
    Vector2 centre = game::Run<Vector2>(GetCenterPosition, SectorAt(system, target.first, target.second), grid);
    Json index = Json::array();
    for (int rank = 1; rank <= (int)ranked.size(); rank++) {
        const ScanOption &option = ranked[rank - 1];
        game::Handle copy(home_star::Copy(system));
        for (int i = 0; i < option.Rolls; i++) game::Run<Object *>(CreateNewRandom, copy.Get());
        Object *scan = Scanning(StaticObject(copy.Get(), ObjectId(scanner)));
        ScanSectorQ.Write<int>(scan, target.first);
        ScanSectorR.Write<int>(scan, target.second);
        game::Run<void>(FinishSectorReveal, scan);
        int64_t viewer = player ? names::PlayerId(player) : OwnerPlayerIdField.Read<int64_t>(copy.Get());
        std::optional<std::string> name;
        if (player) {
            static const game::FieldName PlayerName{names::LogicPlayer, "Name"};
            if (auto *text = PlayerName.Read<game::String *>(player)) name = game::Text(text);
        }
        replay::Recorder replay(copy.Get(), Subtick(copy.Get()), viewer, name);
        replay.Sample();
        char file[16];
        std::snprintf(file, sizeof file, "%02d.json", rank);
        {
            std::ofstream out(fs::path(folder) / file, std::ios::binary | std::ios::trunc);
            out << home_view::Document(false, written, "candidate",
                                       {"candidate " + std::to_string(rank) + ": " + option.Result}, copy.Get(), player,
                                       replay, names::SolarSystemId.Read<int64_t>(copy.Get()));
        }
        index.push_back({{"rank", rank},
                         {"file", file},
                         {"chosen", plan.Chosen && option == *plan.Chosen},
                         {"counter", plan.Counter + option.Rolls},
                         {"rolls", option.Rolls},
                         {"start", option.StartTick ? Json(IsoSeconds(utc::AddSeconds(
                                                          planned, *option.StartTick / (double)TicksPerSecond())))
                                                    : Json()},
                         {"finish", IsoSeconds(utc::AddSeconds(planned, option.FinishTick / (double)TicksPerSecond()))},
                         {"leftAlone", option.LeftAlone},
                         {"crystals", option.Crystals},
                         {"distance", option.Distance ? Json(*option.Distance) : Json()},
                         {"face", option.Face ? Json(*option.Face) : Json()},
                         {"result", option.Result}});
    }
    Json document = {{"hex", home_star::Number(target.first, target.second)},
                     {"centre", {{"x", centre.x}, {"y", centre.y}}},
                     {"edge", EdgeSize.Read<int>(grid)},
                     {"face", face},
                     {"level", face ? FaceBand : DistanceTolerance},
                     {"candidates", index}};
    std::ofstream out(fs::path(folder) / "index.json", std::ios::binary | std::ios::trunc);
    out << document.dump();
}

}  // namespace hades::pilot::scan
