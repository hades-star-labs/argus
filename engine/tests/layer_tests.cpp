// The native layer's own tests: each thing the pilot needs from the game's runtime, on game code where it can be.
#include <doctest.h>

#include "fixture.hpp"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstring>
#include <string>

#include <sys/wait.h>
#include <unistd.h>

using namespace hades;
using test::game::Object;

namespace {

const game::ClassName Int32{"mscorlib", "System", "Int32"};
const game::ClassName Int64{"mscorlib", "System", "Int64"};
const game::ClassName ExceptionClass{"mscorlib", "System", "Exception"};
const game::FieldName ExceptionMessage{ExceptionClass, "_message"};
const game::MethodName GetMessage{ExceptionClass, "get_Message", 0};
const game::ClassName ArrayClass{"mscorlib", "System", "Array"};
const game::MethodName EmptyArray{ArrayClass, "Empty", 0};
const game::ClassName ObjectClass{"mscorlib", "System", "Object"};
const game::ClassName ListClass{"mscorlib", "System.Collections.Generic", "List`1"};
const game::ClassName ThreadClass{"mscorlib", "System.Threading", "Thread"};
const game::MethodName ThreadOverStart{ThreadClass, ".ctor", {"System.Threading.ThreadStart"}};
const game::MethodName ThreadStart{ThreadClass, "Start", 0};
const game::MethodName ThreadJoin{ThreadClass, "Join", 0};
const game::ClassName ThreadStartDelegate{"mscorlib", "System.Threading", "ThreadStart"};
const game::FieldName PlayersInSystem{test::LogicSolarSystem, "m_lstAllPlayersInThisSystem"};
const game::FieldName SortedStaticObjects{test::LogicSolarSystem, "SortedStaticObjects"};
const game::FieldName SystemLog{test::LogicSolarSystem, "SystemLog"};
const game::ClassName PlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::ClassName ProjectileData{"Logic", "Logic", "LogicProjectileData"};
const game::ClassName StaticObject{"Logic", "Logic", "LogicStaticObject"};

std::atomic<int> threadRuns{0};
std::atomic<bool> threadWasAttached{false};

// The code a game delegate is bound to, called with the delegate's target first, which it does not read.
void ThreadBody(Object *) {
    threadWasAttached = game::Runtime().threadCurrent() != nullptr;
    threadRuns++;
}

// Made in a frame of its own, which is then overwritten, so the collector's conservative scan of this thread's stack
// finds no copy of the array's address.
__attribute__((noinline)) void MakeHeldArrays(game::Handle &strong, game::WeakHandle &weak) {
    std::vector<uint8_t> pattern(1 << 20);
    for (size_t i = 0; i < pattern.size(); i++) pattern[i] = (uint8_t)(i * 7 + 3);
    strong = game::Handle((Object *)game::NewBytes(pattern));
    weak = game::WeakHandle((Object *)game::NewBytes(pattern));
}

__attribute__((noinline)) void ScrubStack() {
    volatile uint8_t scratch[64 * 1024];
    for (size_t i = 0; i < sizeof scratch; i++) scratch[i] = 0;
}

__attribute__((noinline)) void MakeGarbage(int megabytes) {
    for (int i = 0; i < megabytes; i++) game::NewBytes(std::vector<uint8_t>(1 << 20));
}

}  // namespace

TEST_CASE("The collector's heap is reported") {
    MESSAGE("heap " << game::Runtime().gcHeapSize() << " bytes, " << game::Runtime().gcUsedSize() << " in use");
}

TEST_CASE("Strings cross both ways") {
    std::string text = "Argus · scan 5 · ✓";
    CHECK(game::Text(game::NewString(text)) == text);
    CHECK(game::Text(game::NewString("")).empty());
    CHECK(game::Text(nullptr).empty());
}

TEST_CASE("Byte arrays cross both ways") {
    std::vector<uint8_t> data{0, 1, 2, 254, 255};
    CHECK(game::Bytes(game::NewBytes(data)) == data);
    CHECK(game::Bytes(game::NewBytes(std::vector<uint8_t>{})).empty());
}

// On this runtime the game's exception cannot be caught in the pilot's frames: it stops the process, named first
// (runtime/game.hpp). So the call is made in a forked copy of this process, whose end is watched from here.
TEST_CASE("Game code given a null argument throws a NullReferenceException") {
    auto login = test::Load(test::MineVisit20);
    auto receive = test::ClientApplication.Get().GetMethod("ReceiveMessage", 1).cast<void>();
    int output[2];
    REQUIRE(pipe(output) == 0);
    pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        dup2(output[1], 2);
        close(output[0]);
        alarm(30);
        game::Invoke([&] { receive[login.app]((Object *)nullptr); });
        _exit(0);
    }
    close(output[1]);
    std::string said;
    char buffer[4096];
    for (ssize_t got; (got = read(output[0], buffer, sizeof buffer)) > 0;) said.append(buffer, (size_t)got);
    close(output[0]);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    // Stopped by abort, or by the layer's report of it, which exits with 134 (128 + SIGABRT).
    INFO("status " << status);
    CHECK(((WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) ||
           (WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGABRT)));
    CHECK(said.find("game exception reached the pilot's frames (this runtime stops the process): "
                    "System.NullReferenceException") != std::string::npos);
    // This process goes on.
    CHECK(game::NewString("still running") != nullptr);
}

TEST_CASE("Our own exception passes through Invoke as itself") {
    CHECK_THROWS_WITH_AS(game::Invoke([] { throw std::runtime_error("ours"); }), "ours", std::runtime_error);
}

TEST_CASE("A missing name is reported with its description") {
    static const game::MethodName misspelt{test::LogicSolarSystem, "Tikc", 0};
    CHECK_THROWS_WITH_AS(misspelt.Get(), "method Logic.LogicSolarSystem in Logic: Tikc(0 parameters): not found",
                         game::LayerError);
    static const game::ClassName missing{"Logic", "Logic", "LogicNoSuchClass"};
    CHECK_THROWS_WITH_AS(missing.Get(), "missing class Logic.LogicNoSuchClass in Logic", game::LayerError);
}

// LogicProjectileData declares GetBaseMaxSpeed(LogicSolarSystem) and GetBaseMaxSpeed(int), and the build has code for
// both: by parameter count it is ambiguous, by parameter type it is found.
TEST_CASE("A method named by a parameter count that several share is refused") {
    static const game::MethodName ambiguous{ProjectileData, "GetBaseMaxSpeed", 1};
    CHECK_THROWS_WITH_AS(ambiguous.Get(),
                         "method Logic.LogicProjectileData in Logic: GetBaseMaxSpeed(1 parameter): it is ambiguous",
                         game::LayerError);
    static const game::MethodName byType{ProjectileData, "GetBaseMaxSpeed", {"System.Int32"}};
    CHECK(byType.Get().IsValid());
}

TEST_CASE("A field written here is read by the game's own code") {
    auto exception = ExceptionClass.Get().CreateNewInstance();
    ExceptionMessage.Write(exception, game::NewString("written through the barrier"));
    game::Collect();
    CHECK(game::Text(game::Call([&] { return GetMessage.As<game::String *>()[exception](); })) ==
          "written through the barrier");
}

// NativeAOT compiled each generic method ahead of time for the type arguments the game uses, and the index does not say
// which instantiation is which: one named by its name alone is refused, and none is instantiated at run time.
TEST_CASE("A generic method is refused: its instantiations share its name") {
    CHECK_THROWS_WITH_AS(EmptyArray.Get(), "method System.Array in mscorlib: Empty(0 parameters): it is ambiguous",
                         game::LayerError);
    CHECK_THROWS_AS(game::MethodBase(reinterpret_cast<void *>(1), "Empty").GetGeneric({ObjectClass.Get()}),
                    game::LayerError);
}

TEST_CASE("A game list is made, filled and read") {
    auto closed = ListClass.Get().GetGeneric({Int32.Get()});
    auto list = (game::List<int> *)closed.CreateNewObjectParameters();
    REQUIRE(list);
    auto add = closed.GetMethod("Add", 1).cast<void>();
    game::Invoke([&] {
        for (int i = 0; i < 10; i++) add[list](i * i);
    });
    CHECK(closed.GetMethod("get_Count", 0).cast<int>()[list]() == 10);
    REQUIRE(list->size == 10);
    CHECK(list->items->m_Items[3] == 9);
}

// The game's own counts and keys, and what the layer reads from the collections' fields (DictionaryEntries,
// SortedListValues), agree. TryGetValue and get_Values are not called: a generic collection's non-virtual methods have
// code for several instantiations under one name, and the index does not say which is this one's.
TEST_CASE("The star's own lists and dictionaries are read through the game's code") {
    auto login = test::Load(test::MineVisit20);

    auto players = PlayersInSystem.Read<Object *>(login.system);
    REQUIRE(players);
    game::Class dictionary(players);
    int count = game::Call([&] { return dictionary.GetMethod("get_Count", 0).cast<int>()[players](); });
    CHECK(count > 0);
    auto keys = game::Call([&] { return dictionary.GetMethod("get_Keys", 0).cast<Object *>()[players](); });
    auto ids = Int64.Get().NewArray<int64_t>(count);
    game::Invoke([&] { game::Class(keys).GetMethod("CopyTo", 2).cast<void>()[keys](ids, 0); });
    auto entries = game::DictionaryEntries<int64_t, Object *>(players);
    REQUIRE((int)entries.size() == count);
    for (int i = 0; i < count; i++) {
        auto entry =
            std::find_if(entries.begin(), entries.end(), [&](const auto &e) { return e.first == ids->m_Items[i]; });
        REQUIRE(entry != entries.end());
        CHECK(game::IsA(entry->second.Get(), PlayerInfo));
    }

    auto sorted = SortedStaticObjects.Read<Object *>(login.system);
    REQUIRE(sorted);
    game::Class sortedList(sorted);
    int objects = game::Call([&] { return sortedList.GetMethod("get_Count", 0).cast<int>()[sorted](); });
    CHECK(objects > 0);
    game::Refs values = game::SortedListValues(sorted);
    REQUIRE((int)values.size() == objects);
    for (const game::Ref &value : values) CHECK(game::IsA(value.Get(), StaticObject));

    // A game list read in place, through the runtime's view of its fields, agrees with the game's own count.
    auto log = SystemLog.Read<game::List<Object *> *>(login.system);
    REQUIRE(log);
    int listed = game::Call([&] { return game::Class((Object *)log).GetMethod("get_Count", 0).cast<int>()[log](); });
    CHECK(log->size == listed);
    MESSAGE(count << " players in the star, " << objects << " static objects, " << listed << " log entries");
}

// NativeAOT attaches a thread at its first call in and detaches it only when the thread ends.
TEST_CASE("A second thread attaches at its first call in and stays attached") {
    auto login = test::Load(test::MineVisit20);
    int expected = test::State(login.system).checksum;
    game::Handle system(login.system);
    bool unattached = false, attached = false, stillAttached = false;
    int checksum = 0;
    std::thread([&] {
        unattached = game::Runtime().threadCurrent() == nullptr;
        {
            game::Entered scope;
            attached = game::Runtime().threadCurrent() != nullptr;
            checksum = test::State(system.Get()).checksum;
            MakeGarbage(32);
            game::Collect();
        }
        stillAttached = game::Runtime().threadCurrent() != nullptr;
    }).join();
    CHECK(unattached);
    CHECK(attached);
    CHECK(checksum == expected);
    CHECK(stillAttached);
}

TEST_CASE("A handle keeps an object through collections, and a weak handle does not") {
    game::Handle strong;
    game::WeakHandle weak;
    MakeHeldArrays(strong, weak);
    ScrubStack();
    for (int round = 0; round < 3; round++) {
        game::Collect();
        MakeGarbage(64);
    }
    game::Collect();
    auto held = strong.As<game::ByteArray>();
    REQUIRE(held);
    REQUIRE(held->capacity == (1 << 20));
    bool intact = true;
    for (size_t i = 0; intact && i < held->capacity; i++) intact = held->m_Items[i] == (uint8_t)(i * 7 + 3);
    CHECK(intact);
    CHECK_MESSAGE(weak.Get() == nullptr, "the unheld array was not collected, so the collections proved nothing");
}

TEST_CASE("The game calls a delegate made here, on a thread of its own") {
    threadRuns = 0;
    threadWasAttached = false;
    auto body = game::NewDelegate(ThreadStartDelegate.Get().str(), reinterpret_cast<void *>(&ThreadBody));
    auto thread = ThreadClass.Get().CreateNewInstance();
    game::Invoke([&] {
        ThreadOverStart.As<void>()[thread](body);
        ThreadStart.As<void>()[thread]();
        ThreadJoin.As<void>()[thread]();
    });
    CHECK(threadRuns == 1);
    CHECK(threadWasAttached);
}
