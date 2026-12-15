// The C++ watcher's tests on the game's NativeAOT build: tests/*.cpp as they are, built against layer-aot through the
// bridge (tests-aot/bridge.hpp ahead of each, bridge.cpp calling the tests' overrides). The runtime starts
// once, from the library and name index at HADES_AOT (default /aot: libHs.App.Android.so, names.tsv), with the game's
// cryptography on OpenSSL as the watcher has it (watcher-aot/crypto.cpp: the client's constructor hashes its tables).
//
// A game exception aborts the process on this runtime (layer-aot/game.hpp), so each test's start is printed
// ("[aot-test] start <n> <name>", n counting from the run's --first) for watcher-cpp.sh test-aot to carry on after it.
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest.h>

#include "bridge.hpp"
#include "crypto.hpp"
#include "game.hpp"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <unistd.h>

namespace {

struct Starts : doctest::IReporter {
    explicit Starts(const doctest::ContextOptions &) {}
    void report_query(const doctest::QueryData &) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats &) override {}
    void test_case_start(const doctest::TestCaseData &test) override {
        if (test.m_skip) return;
        // With HADES_AOT_MEMORY, the process's resident size and the collector's heap at each start (MiB).
        if (std::getenv("HADES_AOT_MEMORY")) {
            long pages = 0, resident = 0;
            if (FILE *statm = std::fopen("/proc/self/statm", "r")) {
                if (std::fscanf(statm, "%ld %ld", &pages, &resident) != 2) resident = 0;
                std::fclose(statm);
            }
            std::fprintf(stdout, "[aot-test] memory resident %ld MiB, heap %lld MiB\n", resident * 4096 / 1048576,
                         (long long)(hades::game::Runtime().gcUsedSize() / 1048576));
        }
        std::fprintf(stdout, "[aot-test] start %d %s\n", ++started, test.m_name);
        std::fflush(stdout);
    }
    void test_case_reenter(const doctest::TestCaseData &) override {}
    void test_case_end(const doctest::CurrentTestCaseStats &) override {}
    void test_case_exception(const doctest::TestCaseException &) override {}
    void subcase_start(const doctest::SubcaseSignature &) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData &) override {}
    void log_message(const doctest::MessageData &) override {}
    void test_case_skipped(const doctest::TestCaseData &) override {}
    int started = 0;
};
REGISTER_LISTENER("aot-starts", 1, Starts);

}  // namespace

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const char *aot = std::getenv("HADES_AOT");
    std::string folder = aot && *aot ? aot : "/aot";
    try {
        hades::game::Start(folder + "/libHs.App.Android.so", folder + "/names.tsv");
        hades::watcher::crypto::Install();
        hades::bnm_bridge::Install();
    } catch (const std::exception &error) {
        std::fprintf(stderr, "the runtime did not start: %s\n", error.what());
        return 2;
    }
    doctest::Context context(argc, argv);
    // The tests' thread works with the game's objects: in managed mode throughout, as every program's main thread is
    // (layer-aot/game.hpp). HADES_AOT_NATIVE_MAIN=1 runs them as before, in native mode between calls, to compare.
    std::optional<hades::game::Entered> life;
    if (!std::getenv("HADES_AOT_NATIVE_MAIN")) life.emplace();
    int result = context.run();
    std::fflush(nullptr);
    _exit(result);
}
