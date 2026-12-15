// The bridge's calls of the tests' overrides (tests-aot/bridge.hpp), where the game calls LogicCallbacks.Instance's
// methods on IL2CPP: OnStartup at the end of ClientApplication's constructor, OnSolarSystemDataReceived when the client
// has taken a star's data (LogicMessageSolarSystemData, handled within ReceiveMessage). Each hook does its part only
// when the tests called the method themselves; a call from the game's own code goes straight on (a frame of this
// program's own between the game's frames would stop the collector walking the stack).
#include "bridge.hpp"

#include <dlfcn.h>

#include <map>
#include <mutex>
#include <vector>

namespace hades::bnm_bridge {

namespace {

using game::Object;

std::mutex lock;
std::map<std::string, std::vector<void *>> &Overrides() {
    static std::map<std::string, std::vector<void *>> overrides;
    return overrides;
}

const game::ClassName LogicCallbacks{"Logic", "Logic", "LogicCallbacks"};
const game::FieldName CallbacksInstance{LogicCallbacks, "Instance"};
const game::ClassName Application{"client_lib", "client_lib", "ClientApplication"};
const game::MethodName ApplicationConstructor{Application, ".ctor", 2};
const game::MethodName ApplicationReceive{Application, "ReceiveMessage", 1};
const game::FieldName CurrentSolarSystem{Application, "CurrentSolarSystem"};

template <typename... A> void Dispatch(const std::string &name, A... arguments) {
    Object *instance = CallbacksInstance.Read<Object *>(nullptr);
    if (!instance) return;
    std::vector<void *> codes;
    {
        std::lock_guard guard(lock);
        auto found = Overrides().find(name);
        if (found != Overrides().end()) codes = found->second;
    }
    for (void *code : codes) reinterpret_cast<void (*)(Object *, A...)>(code)(instance, arguments...);
}

bool FromGame(void *returnAddress) {
    Dl_info info;
    return dladdr(returnAddress, &info) && reinterpret_cast<uintptr_t>(info.dli_fbase) == game::Base();
}

using Constructor = void (*)(Object *, bool, game::String *, const game::MethodInfo *);
using Receive = void (*)(Object *, Object *, const game::MethodInfo *);
void *originalConstructor = nullptr, *originalReceive = nullptr;

void ConstructorHook(Object *app, bool flag, game::String *tables, const game::MethodInfo *method) {
    if (FromGame(__builtin_return_address(0))) {
        [[clang::musttail]] return reinterpret_cast<Constructor>(originalConstructor)(app, flag, tables, method);
    }
    reinterpret_cast<Constructor>(originalConstructor)(app, flag, tables, method);
    Dispatch("OnStartup");
}

void ReceiveHook(Object *app, Object *message, const game::MethodInfo *method) {
    if (FromGame(__builtin_return_address(0))) {
        [[clang::musttail]] return reinterpret_cast<Receive>(originalReceive)(app, message, method);
    }
    reinterpret_cast<Receive>(originalReceive)(app, message, method);
    if (message && game::ShortClassOf(message) == "LogicMessageSolarSystemData") {
        Dispatch("OnSolarSystemDataReceived", CurrentSolarSystem.Read<Object *>(app));
    }
}

}  // namespace

BaseClass::operator game::ClassInfo *() const {
    static std::mutex made;
    static std::map<std::string, std::unique_ptr<game::ClassName>> names;
    std::lock_guard guard(made);
    std::string key = base.name ? std::string(base.space) + "." + base.name : "System.Object";
    auto &name = names[key];
    if (!name) {
        name = base.name ? std::make_unique<game::ClassName>(base.assembly, base.space, base.name)
                         : std::make_unique<game::ClassName>("mscorlib", "System", "Object");
    }
    return name->Info();
}

void Register(const char *name, void *code) {
    std::lock_guard guard(lock);
    Overrides()[name].push_back(code);
}

void Install() {
    game::HookAddress(ApplicationConstructor, reinterpret_cast<void *>(&ConstructorHook), &originalConstructor);
    game::HookAddress(ApplicationReceive, reinterpret_cast<void *>(&ReceiveHook), &originalReceive);
}

}  // namespace hades::bnm_bridge
