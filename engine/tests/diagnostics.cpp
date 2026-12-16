// The bridge's own diagnostics on the NativeAOT build (suite "aot diagnostics", run on request: tests/run.sh <version>
// --test-suite='aot diagnostics'), beside the unchanged tests.
#include <doctest.h>

#include "fixture.hpp"
#include "scan_plan.hpp"

#include <atomic>
#include <csignal>
#include <sys/syscall.h>
#include <unistd.h>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <numeric>
#include <optional>
#include <thread>

using namespace hades;

TEST_SUITE("aot diagnostics" * doctest::skip()) {
    // The pilot's own forecast of the Miner's rolls, as mining_duty_tests' TheForecastRolls... asks it, printed whole
    // (a count and a checksum), to compare one run with collections held off against one with the collector as it is:
    // equal, the forecast keeps nothing the collector moves.
    TEST_CASE("TheWatchersForecastAlone") {
        constexpr int Tps = test::TicksPerSecond;
        auto login = test::Load(test::IdleMiner);
        auto forecast = pilot::scan::ForecastRolls(login.system, 36 * 3600 * Tps, login.player);
        uint64_t sum = std::accumulate(forecast.begin(), forecast.end(), uint64_t{0},
                                       [](uint64_t a, int b) { return a * 1000003 + (uint64_t)b; });
        MESSAGE("forecast: " << forecast.size() << " rolls, checksum " << sum);
    }

    // Whether the pilot's own thread may touch game memory in native mode (outside game::Entered) while another thread
    // allocates, and whether an address in its local variables stays good then. A second thread makes strings without
    // pause (collections, compactions); this thread makes its own string, keeps its address in a local only, and reads
    // the string's MethodTable and characters back directly, in native mode or inside Entered. Counts the reads that
    // came back wrong (the object moved or was collected under the address). Run with a small first generation
    // (DOTNET_GCgen0size=0x100000).
    namespace {
    struct Churn {
        std::atomic<bool> stop{false};
        std::atomic<long> made{0};
        std::thread thread;
        Churn() {
            thread = game::GameThread([this] {
                while (!stop.load()) {
                    game::Invoke([this] {
                        for (int i = 0; i < 2000; i++)
                            game::NewString("churn: a string the collector has to clear away");
                    });
                    game::Collect();  // a full collection, from this thread
                    made += 2000;
                }
            });
        }
        ~Churn() {
            stop = true;
            thread.join();
        }
    };

    bool Intact(game::String *text, void *table, const std::u16string &expected) {
        if (*reinterpret_cast<void **>(text) != table || text->length != (int)expected.size()) return false;
        return std::memcmp(text->chars, expected.data(), expected.size() * 2) == 0;
    }

    struct Outcome {
        int wrong = 0, reads = 0, witnessesMoved = 0;
    };

    // A witness per round, held by a normal handle only, shows whether objects moved during the round.
    Outcome LocalsUnderChurn(bool managed, int rounds) {
        void *table = *reinterpret_cast<void **>(game::NewString("x"));
        int wrong = 0, reads = 0, moved = 0;
        Churn churn;
        for (int r = 0; r < rounds; r++) {
            std::string text = "the pilot's own string number " + std::to_string(r);
            std::u16string expected(text.begin(), text.end());
            game::Ref witness(game::NewString("witness"));
            uintptr_t witnessAt = (uintptr_t)witness.Get();
            auto check = [&](game::String *mine) {
                for (int k = 0; k < 50; k++) {
                    reads++;
                    if (!Intact(mine, table, expected)) {
                        wrong++;
                        return;
                    }
                    std::this_thread::yield();
                }
            };
            if (managed) {
                game::Entered inside;
                check(game::NewString(text));
            } else {
                check(game::NewString(text));
            }
            if ((uintptr_t)witness.Get() != witnessAt) moved++;
        }
        return {wrong, reads, moved};
    }
    }  // namespace

    void Report(const char *mode, int rounds, const Outcome &o) {
        std::string line = std::string(mode) + ": " + std::to_string(o.wrong) + " of " + std::to_string(rounds) +
                           " rounds read back wrong (" + std::to_string(o.reads) + " reads); witnesses moved in " +
                           std::to_string(o.witnessesMoved) + " rounds";
        MESSAGE(line);
    }

    // This thread in native mode (outside Entered) while another collects.
    TEST_CASE("AnAddressInALocalInNativeModeUnderAnotherThreadsCollections") {
        Report("native mode", 20000, LocalsUnderChurn(false, 20000));
    }

    // This thread in managed mode (inside Entered) running this program's code, not the game's, while another collects.
    TEST_CASE("OurCodeInManagedModeUnderAnotherThreadsCollections") {
        Report("inside Entered", 3000, LocalsUnderChurn(true, 3000));
    }

    // Which collections crash: A, the other thread collects while this one waits in native mode; B, this thread
    // collects while the other spins in native mode (after attaching); C, this thread collects while the other spins
    // inside Entered running this program's code. Each about 15 s.
    namespace {
    void CollectFor(std::chrono::seconds length) {
        auto end = std::chrono::steady_clock::now() + length;
        long rounds = 0;
        while (std::chrono::steady_clock::now() < end) {
            game::Invoke([] {
                for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
            });
            game::Collect();
            rounds++;
        }
        std::fprintf(stdout, "collections: %ld\n", rounds);  // not MESSAGE: doctest is for one thread
        std::fflush(stdout);
    }
    }  // namespace

    TEST_CASE("CollectionsFromAnotherThreadWhileThisOneWaits") {
        std::thread other = game::GameThread([] { CollectFor(std::chrono::seconds(15)); });
        other.join();
    }

    TEST_CASE("CollectionsWhileAnotherThreadSpinsInNativeMode") {
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            game::Invoke([] { game::NewString("attached"); });
            // A game thread spinning in this program's code: in managed mode for life, it lets a collection go ahead
            // only at a SafePoint (without, the collector waits for it for good).
            while (!stop.load()) {
                std::this_thread::yield();
                game::SafePoint();
            }
        });
        CollectFor(std::chrono::seconds(15));
        stop = true;
        other.join();
    }

    TEST_CASE("CollectionsWhileAnotherThreadSpinsInsideEntered") {
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            while (!stop.load()) {
                game::Entered inside;
                for (int i = 0; i < 1000 && !stop.load(); i++) {
                    std::this_thread::yield();
                    game::SafePoint();
                }
            }
        });
        CollectFor(std::chrono::seconds(15));
        stop = true;
        other.join();
    }

    // D: this thread makes and drops handles while another collects. E: this thread makes strings while another
    // collects.
    TEST_CASE("HandlesMadeAndDroppedWhileAnotherThreadCollects") {
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            while (!stop.load()) game::Collect();
        });
        game::String *kept = game::NewString("kept");
        long made = 0;
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < end) {
            game::Ref ref(kept);
            made++;
        }
        stop = true;
        other.join();
        std::string line = "handles: " + std::to_string(made);
        MESSAGE(line);
    }

    TEST_CASE("StringsMadeWhileAnotherThreadCollects") {
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            while (!stop.load()) game::Collect();
        });
        long made = 0;
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < end) {
            game::NewString("made while another thread collects");
            made++;
        }
        stop = true;
        other.join();
        std::string line = "strings: " + std::to_string(made);
        MESSAGE(line);
    }

    // F: whether a thread in native mode has its stack scanned. Each round this thread makes a string inside Entered,
    // keeps its address in a local only, makes a weak handle to it (which keeps nothing alive), leaves managed mode and
    // waits while the other thread makes collections; then reads the weak handle: empty, the string was collected under
    // the local (the stack was not scanned); another address, it moved; the same, the local kept it in place.
    // A watchdog for a run that may hang: a plain thread (never in the runtime) that, when `progress` has not moved for
    // 10 s, sends this thread SIGSEGV, so the layer's report (HADES_AOT_SEGV=1) prints where it is stuck.
    struct Watchdog {
        std::atomic<bool> stop{false};
        std::thread thread;
        Watchdog(std::atomic<long> &progress) {
            pid_t target = (pid_t)syscall(SYS_gettid);
            thread = std::thread([this, &progress, target] {
                long last = progress.load();
                auto since = std::chrono::steady_clock::now();
                while (!stop.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    long now = progress.load();
                    if (now != last) {
                        last = now;
                        since = std::chrono::steady_clock::now();
                    } else if (std::chrono::steady_clock::now() - since > std::chrono::seconds(10)) {
                        std::fprintf(stdout, "watchdog: no progress for 10 s; signalling the stuck thread\n");
                        std::fflush(stdout);
                        syscall(SYS_tgkill, getpid(), target, SIGSEGV);
                        return;
                    }
                }
            });
        }
        ~Watchdog() {
            stop = true;
            thread.join();
        }
    };

    TEST_CASE("ALocalOfAThreadInNativeModeKeepsItsObject") {
        std::atomic<long> collections{0};
        Watchdog watchdog(collections);
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            while (!stop.load()) {
                game::Invoke([] {
                    for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
                });
                game::Collect();
                collections++;
            }
        });
        int kept = 0, moved = 0, collected = 0;
        for (int round = 0; round < 200; round++) {
            game::String *volatile local = nullptr;
            std::optional<game::WeakHandle> weak;
            {
                game::Entered inside;
                local = game::NewString("held by a local only, round " + std::to_string(round));
                weak.emplace((game::Object *)local);
            }
            long before = collections.load();
            // Waiting as the layer waits: in managed mode a plain spin would hold the other thread's collections up.
            while (collections.load() < before + 3) game::Sleep(std::chrono::milliseconds(1));
            game::Object *now = weak->Get();
            if (!now)
                collected++;
            else if (now != (game::Object *)local)
                moved++;
            else
                kept++;
        }
        stop = true;
        other.join();
        std::string line = "of 200 strings held by a native-mode local across 3 collections: " + std::to_string(kept) +
                           " kept in place, " + std::to_string(moved) + " moved, " + std::to_string(collected) +
                           " collected";
        MESSAGE(line);
    }

    // G: F's control on one thread: this thread makes the collections itself (from inside the runtime, as every game
    // call that allocates does), with the string's address in its local.
    TEST_CASE("ALocalSurvivesThisThreadsOwnCollections") {
        int kept = 0, moved = 0, collected = 0;
        for (int round = 0; round < 200; round++) {
            game::String *volatile local = nullptr;
            std::optional<game::WeakHandle> weak;
            {
                game::Entered inside;
                local = game::NewString("held by a local only, round " + std::to_string(round));
                weak.emplace((game::Object *)local);
            }
            for (int c = 0; c < 3; c++) {
                game::Invoke([] {
                    for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
                });
                game::Collect();
            }
            game::Object *now = weak->Get();
            if (!now)
                collected++;
            else if (now != (game::Object *)local)
                moved++;
            else
                kept++;
        }
        std::string line =
            "of 200 strings held by a local across this thread's own 3 collections: " + std::to_string(kept) +
            " kept in place, " + std::to_string(moved) + " moved, " + std::to_string(collected) + " collected";
        MESSAGE(line);
    }

    // H and I: F with this thread kept in managed mode, waiting through the game's own Thread.Sleep (H), or running
    // this program's code and calling the game's Thread.Yield between (I), while the other thread collects.
    namespace {
    const game::ClassName ThreadClass{"mscorlib", "System.Threading", "Thread"};
    const game::MethodName SleepMethod{ThreadClass, "Sleep", std::vector<const char *>{"System.Int32"}};
    const game::MethodName YieldMethod{ThreadClass, "Yield", 0};

    // sleep: 0 the game's Thread.Sleep, 1 own code then Thread.Yield, 2 a short native sleep then Thread.Yield.
    void HeldWhileOthersCollect(int sleep, const char *label) {
        std::atomic<long> collections{0};
        std::atomic<bool> stop{false};
        std::thread other = game::GameThread([&] {
            while (!stop.load()) {
                game::Invoke([] {
                    for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
                });
                game::Collect();
                collections++;
            }
        });
        int kept = 0, moved = 0, collected = 0;
        {
            game::Entered life;  // this thread in managed mode throughout
            for (int round = 0; round < 200; round++) {
                game::String *volatile local = game::NewString("held by a local only, round " + std::to_string(round));
                game::WeakHandle weak((game::Object *)local);
                long before = collections.load();
                while (collections.load() < before + 3) {
                    if (sleep == 0) {
                        game::RunStatic<void>(SleepMethod, 1);
                    } else if (sleep == 1) {
                        for (int k = 0; k < 1000; k++) std::atomic_signal_fence(std::memory_order_seq_cst);
                        game::RunStatic<bool>(YieldMethod);
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        game::RunStatic<bool>(YieldMethod);
                    }
                }
                game::Object *now = weak.Get();
                if (!now)
                    collected++;
                else if (now != (game::Object *)local)
                    moved++;
                else
                    kept++;
            }
        }
        stop = true;
        other.join();
        std::string line =
            std::string(label) + ": of 200 strings held by a local across 3 collections: " + std::to_string(kept) +
            " kept in place, " + std::to_string(moved) + " moved, " + std::to_string(collected) + " collected";
        MESSAGE(line);
    }
    }  // namespace

    TEST_CASE("ALocalSurvivesWhileThisThreadSleepsInTheGame") { HeldWhileOthersCollect(0, "managed, Thread.Sleep"); }
    TEST_CASE("ALocalSurvivesWhileThisThreadRunsItsOwnCodeInManagedMode") {
        HeldWhileOthersCollect(1, "managed, own code and Thread.Yield");
    }
    TEST_CASE("ALocalSurvivesWhileThisThreadWaitsInShortSleepsInManagedMode") {
        HeldWhileOthersCollect(2, "managed, 1 ms native sleeps and Thread.Yield");
    }
}

// V: the smallest steps under heap verification (DOTNET_HeapVerify=1), one thread: which of them leaves the heap
// broken.
TEST_CASE("VerifyCollectionsAlone") {
    for (int i = 0; i < 5; i++) game::Collect();
}

TEST_CASE("VerifyStringsThenCollections") {
    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
        game::Collect();
    }
}

TEST_CASE("VerifyOneStringThenCollections") {
    game::NewString("one");
    for (int i = 0; i < 3; i++) game::Collect();
}

TEST_CASE("VerifyAWeakHandleThenCollections") {
    for (int round = 0; round < 5; round++) {
        game::WeakHandle weak((game::Object *)game::NewString("weak"));
        game::Collect();
    }
}

TEST_CASE("VerifyManyRoundsOfStringsAndCollections") {
    for (int round = 0; round < 600; round++) {
        for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
        game::Collect();
    }
}

TEST_CASE("VerifyManyRoundsInsideInvoke") {
    for (int round = 0; round < 600; round++) {
        game::Invoke([] {
            for (int i = 0; i < 2000; i++) game::NewString("a string the collector has to clear away");
        });
        game::Collect();
    }
}

TEST_CASE("VerifyManyRoundsWithALocal") {
    for (int round = 0; round < 600; round++) {
        game::String *volatile local = game::NewString("held by a local only, round " + std::to_string(round));
        (void)local;
        game::Collect();
    }
}

TEST_CASE("VerifyHeldFixedStrings") {
    for (int round = 0; round < 600; round++) {
        game::String *volatile local = game::NewString("held by a local only, round xxx");
        (void)local;
        game::Collect();
    }
}

TEST_CASE("VerifyVaryingStringsNotHeld") {
    for (int round = 0; round < 600; round++) {
        for (int i = 0; i < 20; i++) game::NewString(std::string(1 + (round * 7 + i) % 40, 'x'));
        game::Collect();
    }
}
