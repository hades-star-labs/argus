// The runtime layer's own parts shared by its files (game.cpp, game_types.cpp, game_threads.cpp, game_values.cpp,
// game_hooks.cpp): the name index, the library's base, MethodTables as the runtime lays them out, and Names, which
// resolves the names game.hpp declares. Only runtime/ includes it.
#pragma once

#include "game.hpp"

#include "And64InlineHook.hpp"

#include <dlfcn.h>
#include <link.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

namespace hades::game {

namespace detail {

// ---- The name index -------------------------------------------------------------------------------------------------

struct MethodEntry {
    uintptr_t address;
    bool isStatic;
    std::string name;
    std::vector<std::string> parameters;
    std::string returns;
};

struct FieldEntry {
    std::string kind;  // instance, gc-static, thread-static, nongc-static
    uintptr_t where;   // offset (instance), base pointer cell or the field's own address (statics)
    int offset;
    std::string type;
};

struct Index {
    std::unordered_map<std::string, uintptr_t> types;                   // full name -> MethodTable (virtual address)
    std::unordered_map<uintptr_t, std::string> typeNames;               // MethodTable (virtual address) -> full name
    std::unordered_map<std::string, std::vector<MethodEntry>> methods;  // by declaring type
    std::map<std::pair<std::string, std::string>, FieldEntry> fields;
    std::map<std::pair<std::string, std::string>, int64_t> constants;
    std::map<std::pair<std::string, int64_t>, std::string> enumNames;
    std::unordered_map<std::string, uintptr_t> helpers;
    std::unordered_map<std::string, std::pair<uintptr_t, uintptr_t>> generics;  // instantiation -> (MT, empty items)
    std::vector<std::pair<uintptr_t, std::string>> code;                        // sorted by address, for NameOfCode
    // by declaring type: each declared method's name and parameter types, compiled or not (D lines)
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> declared;
    std::unordered_map<std::string, uintptr_t> staticsBases;  // by type: its non-GC statics base (S lines)
};

extern Index index;
extern char *base;
extern bool started;

uintptr_t Helper(const char *name);

template <typename T>
T At(uintptr_t address) {
    return reinterpret_cast<T>(base + address);
}

// ---- MethodTables ---------------------------------------------------------------------------------------------------

struct MethodTableView {
    uint32_t flags;
    uint32_t baseSize;
    const MethodTableView *related;
    uint16_t vtableSlots;
    uint16_t interfaces;
    uint32_t hashCode;
    void *vtable[1];
};

inline const MethodTableView *View(const ClassInfo *info) { return reinterpret_cast<const MethodTableView *>(info); }

const ClassInfo *Parent(const ClassInfo *info);
std::string TypeName(const ClassInfo *info);
ClassInfo *TypeInfo(const std::string &name);

// ---- Calls into the runtime -----------------------------------------------------------------------------------------

extern thread_local int depth;

// The runtime's Thread for this thread (its TLS block), and whether it is attached and in managed mode.
bool InManagedMode();

}  // namespace detail

using namespace detail;

// ---- Names ----------------------------------------------------------------------------------------------------------

void ReportUnhandledExceptions();

struct Names {
    static std::vector<ClassName *> &Classes() {
        static std::vector<ClassName *> list;
        return list;
    }
    static std::vector<MethodName *> &Methods() {
        static std::vector<MethodName *> list;
        return list;
    }
    static std::vector<FieldName *> &Fields() {
        static std::vector<FieldName *> list;
        return list;
    }
    static std::recursive_mutex &Lock() {
        static std::recursive_mutex lock;
        return lock;
    }

    static bool Resolve(const ClassName &name) {
        LockGuard guard(Lock());
        if (name.class_) return true;
        name.class_ = TypeInfo(name.FullName());
        return name.class_ != nullptr;
    }

    // The runtime's names of parameter types as the IL2CPP layer's callers write them (System.Byte[], Outer/Inner,
    // List<T>) and as the index does (Outer+Inner, List`1<T>), brought to one form.
    static std::string Normal(std::string type) {
        std::string out;
        for (size_t i = 0; i < type.size(); i++) {
            if (type[i] == '`') {
                while (i + 1 < type.size() && isdigit((unsigned char)type[i + 1])) i++;
                continue;
            }
            out += type[i] == '/' ? '+' : type[i];
        }
        return out;
    }

    static const MethodEntry *Find(const std::string &type, const MethodName &name, std::string *why) {
        auto found = index.methods.find(type);
        std::vector<const MethodEntry *> matches;
        if (found != index.methods.end()) {
            for (const MethodEntry &entry : found->second) {
                if (entry.name != name.name_) continue;
                if (!name.parameterTypes_.empty()) {
                    if (entry.parameters.size() != name.parameterTypes_.size()) continue;
                    bool same = true;
                    for (size_t i = 0; i < entry.parameters.size(); i++) {
                        same = same && Normal(entry.parameters[i]) == Normal(name.parameterTypes_[i]);
                    }
                    if (!same) continue;
                } else if ((int)entry.parameters.size() != name.parameters_) {
                    continue;
                }
                if (std::none_of(matches.begin(), matches.end(),
                                 [&](const MethodEntry *m) { return m->address == entry.address; })) {
                    matches.push_back(&entry);
                }
            }
        }
        // As the IL2CPP layer, where every declared method is there to choose from: a name by parameter count that
        // several declared overloads share is refused, even where the compiler kept code for one only.
        int declared = 0;
        auto overloads = index.declared.find(type);
        if (overloads != index.declared.end()) {
            for (const auto &[method, parameters] : overloads->second) {
                if (method != name.name_) continue;
                if (!name.parameterTypes_.empty()) {
                    if (parameters.size() != name.parameterTypes_.size()) continue;
                    bool same = true;
                    for (size_t i = 0; i < parameters.size(); i++) {
                        same = same && Normal(parameters[i]) == Normal(name.parameterTypes_[i]);
                    }
                    if (same) declared++;
                } else if ((int)parameters.size() == name.parameters_) {
                    declared++;
                }
            }
        }
        if (matches.size() == 1 && declared <= 1) return matches[0];
        if (why) {
            if (matches.size() > 1 || declared > 1)
                *why = "it is ambiguous";
            else if (declared == 1)
                *why = "the build has no compiled code for it under that name";
            else
                *why = "not found";
        }
        return nullptr;
    }

    // Methods the compiler folded into another, by the IL2CPP layer's callers' names for them, as the framework's
    // source defines them: Thread.Start() is StartCore(), Thread.Join() JoinInternal(Timeout.Infinite),
    // MemoryStream(byte[]) the five-argument constructor (writable, not publicly visible), BinaryReader(Stream) the
    // three-argument one (UTF-8, not leaving the stream open).
    static bool JoinForever(Object *thread, const MethodInfo *) {
        static const ClassName Thread{"mscorlib", "System.Threading", "Thread"};
        static const MethodName JoinInternal{Thread, "JoinInternal", {"System.Int32"}};
        return ((bool (*)(Object *, int32_t))JoinInternal.Code())(thread, -1);
    }
    static void StreamOverAllBytes(Object *stream, ByteArray *bytes, const MethodInfo *);
    static void ReaderOverUtf8(Object *reader, Object *stream, const MethodInfo *);
    static void *Folded(const std::string &type, const MethodName &name) {
        std::string method = name.name_;
        bool none = name.parameterTypes_.empty() && name.parameters_ == 0;
        auto only = [&](const char *parameter) {
            return name.parameterTypes_.size() == 1 && Normal(name.parameterTypes_[0]) == Normal(parameter);
        };
        if (type == "System.Threading.Thread" && none && method == "Join")
            return reinterpret_cast<void *>(&JoinForever);
        if (type == "System.Threading.Thread" && none && method == "Start") {
            for (const MethodEntry &entry : index.methods[type]) {
                if (entry.name == "StartCore" && entry.parameters.empty()) return At<void *>(entry.address);
            }
        }
        if (type == "System.IO.MemoryStream" && method == ".ctor" && only("System.Byte[]")) {
            return reinterpret_cast<void *>(&StreamOverAllBytes);
        }
        if (type == "System.IO.BinaryReader" && method == ".ctor" && only("System.IO.Stream")) {
            return reinterpret_cast<void *>(&ReaderOverUtf8);
        }
        return nullptr;
    }

    static std::string Resolve(const MethodName &name) {
        LockGuard guard(Lock());
        if (name.code_) return {};
        std::string why;
        const MethodEntry *entry = Find(name.owner_.FullName(), name, &why);
        if (!entry) {
            if (void *folded = Folded(name.owner_.FullName(), name)) {
                name.code_ = folded;
                return {};
            }
            return why;
        }
        name.code_ = At<void *>(entry->address);
        return {};
    }

    // A field on the class or its parents.
    static std::string Resolve(const FieldName &name) {
        LockGuard guard(Lock());
        if (name.kind_ >= 0) return {};
        std::string type = name.owner_.FullName();
        auto constant = index.constants.find({type, name.name_});
        if (constant != index.constants.end()) {
            name.kind_ = 3;
            name.value_ = constant->second;
            return {};
        }
        const ClassInfo *info = Resolve(name.owner_) ? name.owner_.class_ : nullptr;
        for (int guardDepth = 0; guardDepth < 32 && !type.empty(); guardDepth++) {
            auto found = index.fields.find({type, name.name_});
            if (found != index.fields.end()) {
                const FieldEntry &field = found->second;
                name.type_ = field.type;
                if (field.kind == "instance") {
                    name.kind_ = 0;
                    name.where_ = field.where;
                } else if (field.kind == "nongc-static") {
                    name.kind_ = 2;
                    name.where_ = field.where;
                } else if (field.kind == "gc-static") {
                    name.kind_ = 1;
                    name.where_ = field.where;
                    name.value_ = field.offset;
                } else {
                    return "it is a " + field.kind + " field, which this layer does not read";
                }
                return {};
            }
            info = info ? Parent(info) : nullptr;
            type = info ? TypeName(info) : "";
        }
        return "the build's maps have no such field on the class or its parents";
    }
};

}  // namespace hades::game
