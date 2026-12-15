// The bridge between the tests (tests/, unchanged) and the NativeAOT build: included ahead of every test file in the
// NativeAOT tests' build (`make aot-tests`), it gives the BNM names the tests use their meaning on layer-aot, so the
// tests run as they are on the new build until they are moved to it (then this goes).
//   - BNM::Class is the layer's own Class, which answers BNM's calls with the build's own MethodTables and code;
//   - a class "made through BNM" (BNM_CustomClass) is its base class: an object of it is a plain one of the base. Its
//     static methods are their own code, for NewDelegate (myInfo). Its overrides are kept by name and called by
//     bridge.cpp at the points the game would call them on IL2CPP: here the compiler inlined every call of
//     LogicCallbacks' methods (watcher-aot/callbacks_aot.cpp), so the game calls no override itself.
#pragma once

#include "game.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace hades::bnm_bridge {

// A class as BNM::CompileTimeClassBuilder(namespace, name, assembly).Build() names it.
struct ClassDescription {
    const char *space = nullptr, *name = nullptr, *assembly = nullptr;
};

// The base class of a class made through BNM, resolved at its first use (after the runtime starts).
struct BaseClass {
    ClassDescription base;
    operator game::ClassInfo *() const;
};

struct CustomClass {
    // A base of {} is System.Object.
    CustomClass(ClassDescription own, ClassDescription base) : myClass{base} { (void)own; }
    BaseClass myClass;
};

// An override, by its method's name: the code bridge.cpp calls with the object as `this`.
void Register(const char *name, void *code);

template <auto M> struct CustomMethod;

// An instance method: kept by name, called through a function taking the object first.
template <typename C, typename R, typename... A, R (C::*M)(A...)> struct CustomMethod<M> {
    static R Call(game::Object *self, A... arguments) { return (static_cast<C *>(self)->*M)(arguments...); }
    explicit CustomMethod(const char *name) : myInfo(reinterpret_cast<const game::MethodInfo *>(&Call)) {
        Register(name, reinterpret_cast<void *>(&Call));
    }
    const game::MethodInfo *myInfo;
};

// A static method: its own code (a delegate's target is passed first and not read).
template <typename R, typename... A, R (*F)(A...)> struct CustomMethod<F> {
    explicit CustomMethod(const char *) : myInfo(reinterpret_cast<const game::MethodInfo *>(F)) {}
    const game::MethodInfo *myInfo;
};

// Installs the hooks that call the overrides (tests-aot/main.cpp, after the runtime starts).
void Install();

}  // namespace hades::bnm_bridge

namespace BNM {

using Class = hades::game::Class;
using MethodBase = hades::game::MethodBase;

struct CompileTimeClassBuilder {
    CompileTimeClassBuilder(const char *space, const char *name, const char *assembly) : description{space, name, assembly} {}
    hades::bnm_bridge::ClassDescription Build() const { return description; }
    hades::bnm_bridge::ClassDescription description;
};

namespace Defaults {
namespace detail {
template <typename T> const char *Name();
template <> inline const char *Name<void>() { return "Void"; }
template <> inline const char *Name<bool>() { return "Boolean"; }
template <> inline const char *Name<uint8_t>() { return "Byte"; }
template <> inline const char *Name<int16_t>() { return "Int16"; }
template <> inline const char *Name<int>() { return "Int32"; }
template <> inline const char *Name<int64_t>() { return "Int64"; }
template <> inline const char *Name<float>() { return "Single"; }
template <> inline const char *Name<double>() { return "Double"; }
}  // namespace detail

// The System type for a C++ one, as BNM::Defaults::Get<T>().
template <typename T> Class Get() {
    static const hades::game::ClassName name{"mscorlib", "System", detail::Name<T>()};
    return name.Get();
}
}  // namespace Defaults

}  // namespace BNM

#define BNM_CustomClass(_class_, _own_, _base_, ...)                                                                   \
    using BnmBridgeSelf = _class_;                                                                                     \
    static inline const ::hades::bnm_bridge::CustomClass BNMCustomClass { _own_, _base_ }
#define BNM_CustomMethod(_method_, _static_, _returns_, _name_, ...)                                                   \
    static inline const ::hades::bnm_bridge::CustomMethod<&BnmBridgeSelf::_method_> BNMCustomMethod_##_method_ { _name_ }
// On IL2CPP, a check that an override found its game method; here the overrides are called by name (bridge.cpp).
#define HADES_OVERRIDE(_class_, _method_) static_assert(true)
