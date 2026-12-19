#include <doctest.h>

#include "aside.hpp"

using namespace hades;

TEST_CASE("Planning aside may be dropped once its result is taken, as the scan job does with each plan") {
    auto aside = std::make_unique<pilot::scan::Aside<int>>([] { return 42; });
    CHECK(aside->Get() == 42);
    CHECK(aside->Completed());
    aside.reset();
}

TEST_CASE("Planning aside dropped before its result is taken waits for the work") {
    std::atomic<bool> ran{false};
    {
        pilot::scan::Aside<int> aside([&] {
            game::Sleep(std::chrono::milliseconds(50));
            ran = true;
            return 1;
        });
    }
    CHECK(ran.load());
}
