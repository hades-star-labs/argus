// The native layer's own tests: each thing the watcher needs from the game's runtime, on game code where it can be.
#include <doctest.h>

#include "fixture.hpp"

#include <atomic>
#include <cstring>

using namespace hades;
using test::game::Object;

namespace {

const game::ClassName Int32{"mscorlib", "System", "Int32"};
const game::MethodName ParseInt{Int32, "Parse", {"System.String"}};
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
const game::ClassName StaticObject{"Logic", "Logic", "LogicStaticObject"};

std::atomic<int> threadRuns{0};
std::atomic<bool> threadWasAttached{false};

// A class made through BNM whose static method a game delegate is bound to.
struct ThreadBody : Object {
    static void Run() {
        threadWasAttached = game::Runtime().threadCurrent() != nullptr;
        threadRuns++;
    }

    BNM_CustomClass(ThreadBody, BNM::CompileTimeClassBuilder("HadesTests", "ThreadBody", "Logic").Build(), {}, {});
    BNM_CustomMethod(Run, true, BNM::Defaults::Get<void>(), "Run");
};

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

TEST_CASE("The collector's mode is reported") {
    MESSAGE("incremental collection: " << std::string(game::Runtime().gcIsIncremental() ? "yes" : "no")
                                       << ", heap " << game::Runtime().gcHeapSize() << " bytes, "
                                       << game::Runtime().gcUsedSize() << " in use");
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

TEST_CASE("A game exception comes back as a GameException") {
    try {
        game::Call([] { return ParseInt.As<int>()(game::NewString("not a number")); });
        FAIL("no exception");
    } catch (const game::GameException &error) {
        CHECK(error.className == "System.FormatException");
        CHECK(std::string(error.what()).find("FormatException") != std::string::npos);
    }
    CHECK(game::Call([] { return ParseInt.As<int>()(game::NewString("481767933")); }) == 481767933);
}

TEST_CASE("Game code given a null argument throws a NullReferenceException") {
    auto login = test::Load(test::MineVisit20);
    auto receive = test::ClientApplication.Get().GetMethod("ReceiveMessage", 1).cast<void>();
    try {
        game::Invoke([&] { receive[login.app]((Object *)nullptr); });
        FAIL("no exception");
    } catch (const game::GameException &error) {
        CHECK(error.className == "System.NullReferenceException");
    }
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

TEST_CASE("A method named by a parameter count that several share is refused") {
    static const game::ClassName stream{"mscorlib", "System.IO", "MemoryStream"};
    static const game::MethodName ambiguous{stream, ".ctor", 1};
    CHECK_THROWS_AS(ambiguous.Get(), game::LayerError);
}

TEST_CASE("A field written here is read by the game's own code") {
    auto exception = ExceptionClass.Get().CreateNewInstance();
    ExceptionMessage.Write(exception, game::NewString("written through the barrier"));
    game::Collect();
    CHECK(game::Text(game::Call([&] { return GetMessage.As<game::String *>()[exception](); })) ==
          "written through the barrier");
}

TEST_CASE("A generic method runs for a type argument") {
    auto empty = EmptyArray.Get().GetGeneric({ObjectClass.Get()});
    auto array = game::Call([&] { return empty.cast<game::Array<Object *> *>()(); });
    REQUIRE(array);
    CHECK(array->capacity == 0);
}

TEST_CASE("A game list is made, filled and read") {
    auto closed = ListClass.Get().GetGeneric({BNM::Defaults::Get<int>()});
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

TEST_CASE("The star's own lists and dictionaries are read through the game's code") {
    auto login = test::Load(test::MineVisit20);

    auto players = PlayersInSystem.Read<Object *>(login.system);
    REQUIRE(players);
    BNM::Class dictionary(players);
    int count = game::Call([&] { return dictionary.GetMethod("get_Count", 0).cast<int>()[players](); });
    CHECK(count > 0);
    auto keys = game::Call([&] { return dictionary.GetMethod("get_Keys", 0).cast<Object *>()[players](); });
    auto ids = BNM::Defaults::Get<int64_t>().ToClass().NewArray<int64_t>(count);
    game::Invoke([&] { BNM::Class(keys).GetMethod("CopyTo", 2).cast<void>()[keys](ids, 0); });
    for (int i = 0; i < count; i++) {
        Object *info = nullptr;
        bool found = game::Call([&] {
            return dictionary.GetMethod("TryGetValue", 2).cast<bool>()[players](ids->m_Items[i], &info);
        });
        CHECK(found);
        CHECK(game::IsA(info, PlayerInfo));
    }

    auto sorted = SortedStaticObjects.Read<Object *>(login.system);
    REQUIRE(sorted);
    BNM::Class sortedList(sorted);
    int objects = game::Call([&] { return sortedList.GetMethod("get_Count", 0).cast<int>()[sorted](); });
    CHECK(objects > 0);
    auto values = game::Call([&] { return sortedList.GetMethod("get_Values", 0).cast<Object *>()[sorted](); });
    auto item = BNM::Class(values).GetMethod("get_Item", 1).cast<Object *>();
    for (int i = 0; i < objects; i++) CHECK(game::IsA(game::Call([&] { return item[values](i); }), StaticObject));

    // A game list read in place, through BNM's view of its fields, agrees with the game's own count.
    auto log = SystemLog.Read<game::List<Object *> *>(login.system);
    REQUIRE(log);
    int listed = game::Call([&] { return BNM::Class((Object *)log).GetMethod("get_Count", 0).cast<int>()[log](); });
    CHECK(log->size == listed);
    MESSAGE(count << " players in the star, " << objects << " static objects, " << listed << " log entries");
}

TEST_CASE("A second thread attaches, calls in and detaches") {
    auto login = test::Load(test::MineVisit20);
    int expected = test::State(login.system).checksum;
    game::Handle system(login.system);
    bool unattached = false, attached = false, detached = false;
    int checksum = 0;
    std::thread([&] {
        unattached = game::Runtime().threadCurrent() == nullptr;
        {
            game::AttachedThread scope;
            attached = game::Runtime().threadCurrent() != nullptr;
            checksum = test::State(system.Get()).checksum;
            MakeGarbage(32);
            game::Collect();
        }
        detached = game::Runtime().threadCurrent() == nullptr;
    }).join();
    CHECK(unattached);
    CHECK(attached);
    CHECK(checksum == expected);
    CHECK(detached);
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
    auto body = game::NewDelegate(ThreadStartDelegate.Get(), ThreadBody::BNMCustomMethod_Run.myInfo);
    auto thread = ThreadClass.Get().CreateNewInstance();
    game::Invoke([&] {
        ThreadOverStart.As<void>()[thread](body);
        ThreadStart.As<void>()[thread]();
        ThreadJoin.As<void>()[thread]();
    });
    CHECK(threadRuns == 1);
    CHECK(threadWasAttached);
}
