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

namespace {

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

Index index;
char *base = nullptr;
bool started = false;

std::vector<std::string> Split(const std::string &line, char separator) {
    std::vector<std::string> cells;
    std::string cell;
    std::istringstream stream(line);
    while (std::getline(stream, cell, separator)) cells.push_back(cell);
    if (!line.empty() && line.back() == separator) cells.emplace_back();
    return cells;
}

// A parameter list: split on the commas outside generic arguments' <>.
std::vector<std::string> Parameters(const std::string &list) {
    std::vector<std::string> out;
    if (list.empty()) return out;
    int nesting = 0;
    std::string cell;
    for (char c : list) {
        if (c == '<') nesting++;
        if (c == '>') nesting--;
        if (c == ',' && nesting == 0) {
            out.push_back(cell);
            cell.clear();
        } else {
            cell += c;
        }
    }
    out.push_back(cell);
    return out;
}

void LoadIndex(const std::string &path) {
    std::ifstream file(path);
    if (!file) throw LayerError("could not read the name index " + path + " (make game-index writes it)");
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> c = Split(line, '\t');
        switch (c[0][0]) {
            case 'T': {
                uintptr_t mt = std::stoull(c[1], nullptr, 16);
                index.types.emplace(c[2], mt);
                index.typeNames.emplace(mt, c[2]);
                break;
            }
            case 'M': {
                MethodEntry entry{std::stoull(c[1], nullptr, 16), c[2] == "1", c[4], Parameters(c[5]),
                                  c.size() > 6 ? c[6] : ""};
                index.code.emplace_back(entry.address, c[3] + "." + c[4]);
                index.methods[c[3]].push_back(std::move(entry));
                break;
            }
            case 'F': {
                FieldEntry entry;
                entry.kind = c[3];
                if (entry.kind == "instance") {
                    entry.where = std::stoull(c[4]);
                    entry.offset = 0;
                    entry.type = c.size() > 5 ? c[5] : "";
                } else {
                    entry.where = std::stoull(c[4], nullptr, 16);
                    entry.offset = std::stoi(c[5]);
                    entry.type = c.size() > 6 ? c[6] : "";
                }
                index.fields.emplace(std::make_pair(c[1], c[2]), entry);
                break;
            }
            case 'C': {
                int64_t value = std::stoll(c[3]);
                index.constants.emplace(std::make_pair(c[1], c[2]), value);
                index.enumNames.emplace(std::make_pair(c[1], value), c[2]);
                break;
            }
            case 'G':
                index.generics.emplace(c[1],
                                       std::make_pair(std::stoull(c[2], nullptr, 16), std::stoull(c[3], nullptr, 16)));
                index.typeNames.emplace(std::stoull(c[2], nullptr, 16), c[1]);
                break;
            case 'S':
                index.staticsBases.emplace(c[1], std::stoull(c[2], nullptr, 16));
                break;
            case 'D':
                index.declared[c[1]].emplace_back(c[2], Parameters(c.size() > 3 ? c[3] : ""));
                break;
            case 'H':
                index.helpers.emplace(c[1], std::stoull(c[2], nullptr, 16));
                break;
        }
    }
    std::sort(index.code.begin(), index.code.end());
    if (index.types.empty() || index.helpers.empty()) throw LayerError("the name index " + path + " is empty");
}

uintptr_t Helper(const char *name) {
    auto found = index.helpers.find(name);
    if (found == index.helpers.end()) throw LayerError(std::string("the name index lacks the helper ") + name);
    return found->second;
}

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

const MethodTableView *View(const ClassInfo *info) { return reinterpret_cast<const MethodTableView *>(info); }

// The parent class: RelatedType for a plain class (kind 0); none for arrays and the rest.
const ClassInfo *Parent(const ClassInfo *info) {
    const MethodTableView *mt = View(info);
    if ((mt->flags & 0x30000) != 0) return nullptr;
    return reinterpret_cast<const ClassInfo *>(mt->related);
}

std::string TypeName(const ClassInfo *info) {
    auto found = index.typeNames.find(reinterpret_cast<uintptr_t>(info) - reinterpret_cast<uintptr_t>(base));
    return found == index.typeNames.end() ? std::string() : found->second;
}

ClassInfo *TypeInfo(const std::string &name) {
    auto found = index.types.find(name);
    return found == index.types.end() ? nullptr : At<ClassInfo *>(found->second);
}

// ---- Calls into the runtime -----------------------------------------------------------------------------------------

thread_local int depth = 0;

// The runtime's Thread for this thread (its TLS block), and whether it is attached and in managed mode: attached is
// flag bit 0 at 64, managed mode has no transition frame at 72 (RhpReversePInvoke, 66253 0xcfad08).
bool InManagedMode() {
    auto get = At<char *(*)(void *)>(Helper("TlsGetAddr"));
    char *thread = get(At<void *>(Helper("ThreadTlsIndex")));
    uint32_t flags;
    void *transition;
    std::memcpy(&flags, thread + 64, sizeof flags);
    std::memcpy(&transition, thread + 72, sizeof transition);
    return (flags & 1) && transition == nullptr;
}

// ---- Reports --------------------------------------------------------------------------------------------------------

void WriteUnhandled(int32_t reason, Object *exception);

// The exception the runtime is dispatching on this thread, if any: the newest of the thread's exception records
// (Thread::m_pExInfoStackHead, at 0x80 on arm64) and its object (ExInfo::m_exception, at 0x10), as the runtime's
// RhpThrowImpl stores them (AsmOffsets.h and thread.h of this build, and its code in the runtime pack). A game
// exception that meets this program's frames stops the process from the runtime's stack walk, not by the fail-fast
// paths ReportUnhandledExceptions hooks, so this is where it is named.
Object *ExceptionBeingThrown() {
    if (!started) return nullptr;
    char *thread = At<char *(*)(void *)>(Helper("TlsGetAddr"))(At<void *>(Helper("ThreadTlsIndex")));
    char *record = thread ? *reinterpret_cast<char **>(thread + 0x80) : nullptr;
    return record ? *reinterpret_cast<Object **>(record + 0x10) : nullptr;
}

void Report(int signal, siginfo_t *, void *context) {
    if (signal == SIGABRT) {
        if (Object *thrown = ExceptionBeingThrown()) WriteUnhandled(0, thrown);
    }
    auto *uc = static_cast<ucontext_t *>(context);
    uintptr_t fp = uc->uc_mcontext.regs[29];
    std::string text = "game runtime stopped the process (signal " + std::to_string(signal) + "); stack:\n";
    char registers[160];
    std::snprintf(registers, sizeof registers, "  x0 %#llx x1 %#llx x2 %#llx lr %s\n",
                  (unsigned long long)uc->uc_mcontext.regs[0], (unsigned long long)uc->uc_mcontext.regs[1],
                  (unsigned long long)uc->uc_mcontext.regs[2], NameOfCode(uc->uc_mcontext.regs[30]).c_str());
    text += registers;
    text += "  " + NameOfCode(uc->uc_mcontext.pc) + "\n";
    for (int i = 0; i < 64 && fp; i++) {
        auto *frame = reinterpret_cast<uintptr_t *>(fp);
        text += "  " + NameOfCode(frame[1]) + "\n";
        if (frame[0] <= fp) break;
        fp = frame[0];
    }
    (void)!write(2, text.data(), text.size());
    _Exit(128 + signal);
}

}  // namespace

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

std::vector<std::string> missing;

ClassName::ClassName(const char *assembly, const char *space, const char *name)
    : assembly_(assembly), space_(space), name_(name) {
    LockGuard guard(Names::Lock());
    Names::Classes().push_back(this);
}
ClassName::ClassName(const ClassName &outer, const char *name)
    : outer_(&outer), assembly_(""), space_(""), name_(name) {
    LockGuard guard(Names::Lock());
    Names::Classes().push_back(this);
}
std::string ClassName::FullName() const {
    if (outer_) return outer_->FullName() + "+" + name_;
    return std::string(space_).empty() ? std::string(name_) : std::string(space_) + "." + name_;
}
// As the IL2CPP layer describes names (its errors are the same text on both builds).
// As the game's code does before using a class's statics: the runtime runs the static constructor once, if the
// class has one still to run (its context, 8 before the non-GC statics base, is cleared once it has). A class the
// index found no such check for has none the game waits on.
void ClassName::Initialise() const {
    auto found = index.staticsBases.find(FullName());
    if (found == index.staticsBases.end()) return;
    Entered inside;
    char *statics = At<char *>(found->second);
    if (*reinterpret_cast<void *volatile *>(statics - 8) == nullptr) return;
    At<void (*)(void *, void *)>(Helper("EnsureClassConstructor"))(statics - 8, statics);
}

std::string ClassName::Describe() const {
    if (outer_) return outer_->Describe() + "/" + name_;
    return std::string(space_) + (*space_ ? "." : "") + name_ + " in " + assembly_;
}
Class ClassName::Get() const {
    if (Names::Resolve(*this)) return Class(class_);
    // A generic definition (List`1): no MethodTable of its own here, only its instantiations' (Class::GetGeneric).
    std::string definition = FullName();
    for (const auto &[name, entry] : index.generics) {
        if (name.compare(0, definition.size() + 1, definition + "<") == 0) return Class::Definition(definition);
    }
    throw LayerError("missing class " + Describe());
}

Object *Class::CreateNewInstance() const {
    if (!info_) throw LayerError("new object of a missing class");
    Entered inside;
    return At<Object *(*)(ClassInfo *)>(Helper("RhpNewFast"))(info_);
}

Object *Class::CreateNewObjectParameters() const {
    Object *made = CreateNewInstance();
    std::string own = TypeName(info_);
    if (own.rfind("System.Collections.Generic.List`1<", 0) == 0) {
        // The constructor is shared code the index cannot tell apart: as it does, _items an empty T[].
        ClassInfo *element = TypeInfo(own.substr(34, own.size() - 35));
        if (!element) {
            auto generic = index.generics.find(own.substr(34, own.size() - 35));
            if (generic != index.generics.end()) element = At<ClassInfo *>(generic->second.first);
        }
        if (!element) throw LayerError("a new " + own + ": its element type is not in the index");
        auto *list = reinterpret_cast<List<Object *> *>(made);
        FieldName::AssignReference(reinterpret_cast<Object **>(&list->items), Class(element).NewArrayOf(0));
        return made;
    }
    std::string type = TypeName(info_);
    auto found = index.methods.find(type);
    if (found != index.methods.end()) {
        for (const MethodEntry &entry : found->second) {
            if (entry.name == ".ctor" && entry.parameters.empty()) {
                Entered inside;
                At<void (*)(Object *)>(entry.address)(made);
                break;
            }
        }
    }
    return made;
}

std::string Class::str() const { return info_ ? TypeName(info_) : "(none)"; }

// ---- Generic instantiations and a type's own code (Class's BNM-like calls) ------------------------------------------

namespace {

// The library's loaded segment holding an address: MethodTables are read only within the one they are in.
struct Segment {
    uintptr_t start = 0, end = 0;
};

Segment SegmentOf(uintptr_t address) {
    struct Search {
        uintptr_t address, base;
        Segment found;
    } search{address, reinterpret_cast<uintptr_t>(base), {}};
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) {
            auto *s = static_cast<Search *>(data);
            if (info->dlpi_addr != s->base) return 0;
            for (int i = 0; i < info->dlpi_phnum; i++) {
                const ElfW(Phdr) &h = info->dlpi_phdr[i];
                if (h.p_type != PT_LOAD) continue;
                uintptr_t start = info->dlpi_addr + h.p_vaddr, end = start + h.p_memsz;
                if (s->address >= start && s->address < end) s->found = {start, end};
            }
            return 1;
        },
        &search);
    return search.found;
}

// A 32-bit relative pointer (the MethodTable's optional fields here), resolved.
uintptr_t Relative(uintptr_t at) { return at + *reinterpret_cast<const int32_t *>(at); }

// Where a MethodTable's optional fields start: after its vtable and its interface map.
uintptr_t OptionalFields(const ClassInfo *info) {
    const MethodTableView *mt = View(info);
    return reinterpret_cast<uintptr_t>(info) + 0x18 + 8 * (uintptr_t)mt->vtableSlots + 8 * (uintptr_t)mt->interfaces;
}

// The type arguments in a generic instantiation's name, split at its top level.
std::vector<std::string> TypeArguments(const std::string &name) {
    std::vector<std::string> arguments;
    size_t open = name.find('<');
    if (open == std::string::npos || name.back() != '>') return arguments;
    int nesting = 0;
    std::string current;
    for (size_t i = open + 1; i + 1 < name.size(); i++) {
        char c = name[i];
        if (c == '<') nesting++;
        if (c == '>') nesting--;
        if (c == ',' && nesting == 0) {
            arguments.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    arguments.push_back(current);
    return arguments;
}

std::mutex foundLock;

}  // namespace

Class::Class(Object *object) : info_(object ? *reinterpret_cast<ClassInfo **>(object) : nullptr) {}

// An instantiation the index names is taken as it is. Otherwise one it names of the same definition is the template:
// the optional field holding its type argument (a relative pointer to the argument's MethodTable, the definition's in
// the field before it, as the build lays out a one-argument instantiation) is found, and the template's segment is
// searched for the MethodTable alike in its first word, parent, vtable and interface counts and definition, whose
// field holds the wanted argument.
Class Class::GetGeneric(const std::vector<Class> &arguments) const {
    // The definition by its name: the Class ClassName gives for it (the index names some definitions' MethodTables).
    std::string definition = definition_.empty() ? TypeName(info_) : definition_;
    if (definition.find('`') == std::string::npos || definition.find('<') != std::string::npos) {
        throw LayerError("GetGeneric of " + str() + ", which is no generic definition");
    }
    return Definition(definition).Instantiate(arguments);
}

Class Class::Instantiate(const std::vector<Class> &arguments) const {
    std::string name = definition_ + "<";
    for (size_t i = 0; i < arguments.size(); i++) {
        if (!arguments[i].info_) throw LayerError("GetGeneric of " + definition_ + " with a missing type argument");
        name += (i ? "," : "") + TypeName(arguments[i].info_);
    }
    name += ">";
    LockGuard guard(foundLock);
    auto known = index.generics.find(name);
    if (known != index.generics.end()) return Class(At<ClassInfo *>(known->second.first));
    if (arguments.size() != 1)
        throw LayerError("the index has no " + name + " (only one-argument ones are searched for)");
    uintptr_t wanted = reinterpret_cast<uintptr_t>(arguments[0].info_);
    for (const auto &[templateName, entry] : index.generics) {
        if (templateName.compare(0, definition_.size() + 1, definition_ + "<") != 0) continue;
        std::vector<std::string> templateArguments = TypeArguments(templateName);
        if (templateArguments.size() != 1) continue;
        ClassInfo *argument = TypeInfo(templateArguments[0]);
        if (!argument) continue;
        auto *pattern = At<ClassInfo *>(entry.first);
        uintptr_t fields = OptionalFields(pattern), at = 0;
        for (uintptr_t k = 4; k < 64 && !at; k += 4) {
            if (Relative(fields + k) == reinterpret_cast<uintptr_t>(argument)) at = k;
        }
        if (!at) continue;
        uintptr_t definition = Relative(fields + at - 4);
        const MethodTableView *p = View(pattern);
        Segment segment = SegmentOf(entry.first + reinterpret_cast<uintptr_t>(base));
        for (uintptr_t c = segment.start; c + 0x200 < segment.end; c += 8) {
            auto *candidate = reinterpret_cast<const MethodTableView *>(c);
            if (candidate->flags != p->flags || candidate->baseSize != p->baseSize ||
                candidate->related != p->related || candidate->vtableSlots != p->vtableSlots ||
                candidate->interfaces != p->interfaces) {
                continue;
            }
            uintptr_t optional = OptionalFields(reinterpret_cast<const ClassInfo *>(c));
            if (optional + at + 4 > segment.end) continue;
            if (Relative(optional + at) != wanted || Relative(optional + at - 4) != definition) continue;
            index.generics.emplace(name, std::make_pair(c - reinterpret_cast<uintptr_t>(base), 0ull));
            index.typeNames.emplace(c - reinterpret_cast<uintptr_t>(base), name);
            return Class(reinterpret_cast<ClassInfo *>(c));
        }
    }
    throw LayerError("the build has no " + name + " (no code of the game's makes one)");
}

// An array type's MethodTable: the index's, else one alike in kind and vtable to a known array's, of this element
// (an array's RelatedType). The known arrays: those the index names, and the empty arrays it lists for List`1s.
Object *Class::NewArrayOf(size_t length) const {
    if (!info_) throw LayerError("NewArray of a missing class");
    std::string name = TypeName(info_) + "[]";
    ClassInfo *arrayType = nullptr;
    {
        LockGuard guard(foundLock);
        auto known = index.generics.find(name);
        if (known != index.generics.end()) arrayType = At<ClassInfo *>(known->second.first);
        std::vector<const ClassInfo *> patterns;
        for (const auto &[generic, entry] : index.generics) {
            if (!arrayType && generic.size() > 2 && generic.compare(generic.size() - 2, 2, "[]") == 0) {
                patterns.push_back(At<ClassInfo *>(entry.first));
            }
            if (!arrayType && entry.second) patterns.push_back(*At<ClassInfo **>(entry.second));
        }
        for (const ClassInfo *pattern : patterns) {
            if (arrayType) break;
            const MethodTableView *p = View(pattern);
            Segment segment = SegmentOf(reinterpret_cast<uintptr_t>(pattern));
            for (uintptr_t c = segment.start; c + 0x40 < segment.end; c += 8) {
                auto *candidate = reinterpret_cast<const MethodTableView *>(c);
                if (reinterpret_cast<uintptr_t>(candidate->related) != reinterpret_cast<uintptr_t>(info_) ||
                    (candidate->flags & 0x30000) != (p->flags & 0x30000) || candidate->vtableSlots != p->vtableSlots ||
                    candidate->baseSize != p->baseSize) {
                    continue;
                }
                arrayType = reinterpret_cast<ClassInfo *>(c);
                index.generics.emplace(name, std::make_pair(c - reinterpret_cast<uintptr_t>(base), 0ull));
                index.typeNames.emplace(c - reinterpret_cast<uintptr_t>(base), name);
                break;
            }
        }
    }
    if (!arrayType) throw LayerError("the build has no " + name);
    // RhpNewArray sizes every object as 24 bytes and its elements (index.py, RhNewString): right for an array of one
    // dimension, and for nothing else.
    if (View(arrayType)->baseSize != 24) throw LayerError(name + " is not an array RhpNewArray can make");
    Entered inside;
    return At<Object *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(arrayType, (intptr_t)length);
}

namespace {

// Each method of the index's whose code a MethodTable reaches: its vtable's slots, and the tables its optional
// fields point to (the sealed vtable among them, where the methods implementing interfaces are), read as relative
// pointers while they land on code the index names.
std::vector<const MethodEntry *> ReachedMethods(const ClassInfo *info) {
    static std::map<uintptr_t, const MethodEntry *> byAddress = [] {
        std::map<uintptr_t, const MethodEntry *> made;
        for (const auto &[owner, entries] : index.methods) {
            for (const MethodEntry &entry : entries) made.emplace(entry.address, &entry);
        }
        return made;
    }();
    std::vector<const MethodEntry *> reached;
    auto add = [&](uintptr_t code) {
        if (code < reinterpret_cast<uintptr_t>(base)) return false;
        auto found = byAddress.find(code - reinterpret_cast<uintptr_t>(base));
        if (found == byAddress.end()) return false;
        reached.push_back(found->second);
        return true;
    };
    const MethodTableView *mt = View(info);
    for (int i = 0; i < mt->vtableSlots; i++) add(reinterpret_cast<uintptr_t>(mt->vtable[i]));
    Segment own = SegmentOf(reinterpret_cast<uintptr_t>(info));
    uintptr_t fields = OptionalFields(info);
    for (uintptr_t k = 0; k < 32 && fields + k + 4 <= own.end; k += 4) {
        uintptr_t table = Relative(fields + k);
        Segment segment = SegmentOf(table);
        if (!segment.start) continue;
        for (int i = 0, misses = 0; i < 512 && misses < 2 && table + 4 * i + 4 <= segment.end; i++) {
            misses = add(Relative(table + 4 * i)) ? 0 : misses + 1;
        }
    }
    return reached;
}

}  // namespace

MethodBase Class::GetMethod(const std::string &name, int parameters) const {
    std::string describe = str() + ": " + name + "(" + std::to_string(parameters) + " parameters)";
    if (!info_) throw LayerError("GetMethod " + describe + " on a missing class");
    auto fits = [&](const MethodEntry *entry, bool explicitly) {
        if ((int)entry->parameters.size() != parameters) return false;
        if (entry->name == name) return true;
        return explicitly && entry->name.size() > name.size() + 1 &&
               entry->name.compare(entry->name.size() - name.size() - 1, name.size() + 1, "." + name) == 0;
    };
    for (bool explicitly : {false, true}) {
        for (const ClassInfo *c = info_; c; c = Parent(c)) {
            for (const MethodEntry *entry : ReachedMethods(c)) {
                if (fits(entry, explicitly)) return MethodBase(At<void *>(entry->address), describe);
            }
        }
    }
    // Not reached through the MethodTable: by name, where the build has a single method so named.
    for (const ClassInfo *c = info_; c; c = Parent(c)) {
        std::string type = TypeName(c);
        if (type.find('<') != std::string::npos) type = type.substr(0, type.find('<'));
        auto found = index.methods.find(type);
        if (found == index.methods.end()) continue;
        std::vector<const MethodEntry *> matches;
        for (const MethodEntry &entry : found->second) {
            if (fits(&entry, false)) matches.push_back(&entry);
        }
        if (matches.size() == 1) return MethodBase(At<void *>(matches[0]->address), describe);
        if (matches.size() > 1) {
            std::string reachedNames;
            if (std::getenv("HADES_AOT_REACH")) {
                for (const MethodEntry *r : ReachedMethods(info_)) reachedNames += " " + r->name;
            }
            throw LayerError("method " + describe + ": " + std::to_string(matches.size()) +
                             " instantiations' code so named, none reached from its MethodTable" + reachedNames);
        }
    }
    throw LayerError("method " + describe + ": not found");
}

MethodBase MethodBase::GetGeneric(const std::vector<Class> &) const {
    throw LayerError("generic method " + describe_ +
                     ": NativeAOT compiled generic methods ahead of time only; none is instantiated at run time");
}

MethodName::MethodName(const ClassName &owner, const char *name, int parameters)
    : owner_(owner), name_(name), parameters_(parameters) {
    LockGuard guard(Names::Lock());
    Names::Methods().push_back(this);
}
MethodName::MethodName(const ClassName &owner, const char *name, std::vector<const char *> parameterTypes)
    : owner_(owner), name_(name), parameters_((int)parameterTypes.size()), parameterTypes_(std::move(parameterTypes)) {
    LockGuard guard(Names::Lock());
    Names::Methods().push_back(this);
}
std::string MethodName::Describe() const {
    std::string parameters;
    if (parameterTypes_.empty() && parameters_ >= 0) {
        parameters = std::to_string(parameters_) + " parameter" + (parameters_ == 1 ? "" : "s");
    } else {
        for (const char *type : parameterTypes_) parameters += (parameters.empty() ? "" : ", ") + std::string(type);
    }
    return owner_.Describe() + ": " + name_ + "(" + parameters + ")";
}
void *MethodName::Code() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("method " + Describe() + ": " + why);
    return code_;
}

FieldName::FieldName(const ClassName &owner, const char *name) : owner_(owner), name_(name) {
    LockGuard guard(Names::Lock());
    Names::Fields().push_back(this);
}
std::string FieldName::Describe() const { return owner_.Describe() + ": " + name_; }
bool FieldName::IsStatic() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("field " + Describe() + ": " + why);
    return kind_ != 0;
}
void *FieldName::Address(Object *instance) const {
    std::string why = Names::Resolve(*this);
    if (!why.empty()) throw LayerError("field " + Describe() + ": " + why);
    switch (kind_) {
        case 0:
            if (!instance) throw LayerError("field " + Describe() + " read on a null object");
            return (char *)instance + where_;
        case 1: {
            char *statics = *At<char **>(where_);
            if (!statics) throw LayerError("field " + Describe() + ": its class's statics are not made yet");
            return statics + value_;
        }
        case 2:
            return At<void *>(where_);
        default:
            throw LayerError("field " + Describe() + " is a constant: use Constant");
    }
}
void FieldName::CheckWidth(size_t size, bool pointer) const {
    static const bool auditing = getenv("HADES_AOT_WIDTHS") != nullptr;
    if (!auditing || type_.empty()) return;
    static const std::map<std::string, size_t> primitives{
        {"System.Boolean", 1}, {"System.Byte", 1},   {"System.SByte", 1},  {"System.Int16", 2},  {"System.UInt16", 2},
        {"System.Char", 2},    {"System.Int32", 4},  {"System.UInt32", 4}, {"System.Single", 4}, {"System.Int64", 8},
        {"System.UInt64", 8},  {"System.Double", 8}, {"System.IntPtr", 8}, {"System.UIntPtr", 8}};
    size_t expected = 0;
    bool reference = false;
    auto primitive = primitives.find(type_);
    if (primitive != primitives.end()) {
        expected = primitive->second;
    } else if (type_ == "System.String" || type_ == "System.Object" || type_.back() == ']' || [&] {
                   for (const char *collection :
                        {"List`1<", "Dictionary`2<", "HashSet`1<", "SortedList`2<", "Queue`1<", "Stack`1<"}) {
                       if (type_.rfind(std::string("System.Collections.Generic.") + collection, 0) == 0) return true;
                   }
                   return false;
               }()) {
        expected = 8;
        reference = true;
    } else {
        return;  // an enum, a struct or a class: not told apart by name here
    }
    if (size == expected && (!pointer || reference || type_ == "System.IntPtr" || type_ == "System.UIntPtr")) return;
    static std::mutex lock;
    static std::set<std::string> told;
    std::string line = "width: " + Describe() + " is " + type_ + " (" + std::to_string(expected) + " bytes), used as " +
                       std::to_string(size) + (pointer ? " (a pointer)" : "") + "\n";
    LockGuard guard(lock);
    if (told.insert(line).second) (void)!write(2, line.data(), line.size());
}

int64_t FieldName::ConstantValue() const {
    std::string why = Names::Resolve(*this);
    if (!why.empty() || kind_ != 3) throw LayerError("field " + Describe() + " is no constant the index knows");
    return value_;
}
void FieldName::AssignReference(Object **slot, Object *value) {
    void *helper = At<void *>(Helper("RhpAssignRef"));
    register Object **x14 asm("x14") = slot;
    register Object *x15 asm("x15") = value;
    asm volatile("blr %2" : "+r"(x14), "+r"(x15) : "r"(helper) : "x12", "x16", "x17", "x30", "memory");
}

// ---- The runtime ----------------------------------------------------------------------------------------------------

uintptr_t Base() { return reinterpret_cast<uintptr_t>(base); }

std::string NameOfCode(uintptr_t address) {
    Dl_info info{};
    if (address && dladdr(reinterpret_cast<void *>(address), &info) && info.dli_fname &&
        !std::strstr(info.dli_fname, "libHs.App.Android")) {
        char text[64];
        if (!info.dli_sname) {  // no exported name: the offset in the file, for llvm-symbolizer
            std::snprintf(text, sizeof text, "+%#lx", (unsigned long)(address - (uintptr_t)info.dli_fbase));
            return std::string("[") + info.dli_fname + text + "]";
        }
        std::snprintf(text, sizeof text, "+%#lx", (unsigned long)(address - (uintptr_t)info.dli_saddr));
        return std::string("[") + info.dli_sname + text + "]";
    }
    if (!base || address < Base()) return "?";
    uintptr_t va = address - Base();
    auto after = std::upper_bound(index.code.begin(), index.code.end(), std::make_pair(va, std::string("\xff")));
    char text[64];
    std::snprintf(text, sizeof text, "%#lx", (unsigned long)va);
    if (after == index.code.begin()) return text;
    --after;
    if (va - after->first > 0x4000) return std::string(text) + " (past " + after->second + ")";
    return std::string(text) + " " + after->second + "+" + std::to_string(va - after->first);
}

// By the thread's real mode, not by depth: inside an Entered a thread is in native mode again in a Blocking, or when
// the game's code it called calls out of managed code (a P/Invoke: Thread.Sleep, the collector) and back to ours.
Entered::Entered() {
    depth++;
    if (InManagedMode()) return;  // already: an outer Entered, or a hook's code, called by the game
    At<void (*)(void *)>(Helper("ReversePInvokeEnter"))(frame_);
    entered_ = true;
}

Entered::~Entered() {
    depth--;
    if (entered_) At<void (*)(void *)>(Helper("ReversePInvokeReturn"))(frame_);
}

void Start(const std::string &library, const std::string &indexPath) {
    if (started) throw LayerError("the runtime is started already");
    LoadIndex(indexPath);
    // The collector scans stacks conservatively: it cannot walk through this program's frames.
    setenv("DOTNET_gcConservative", "1", 0);
    // The runtime loads ICU itself, by name, and stops the process without it: Android's stands in from Termux,
    // found through LD_LIBRARY_PATH, which the loader reads at the process's start (the userland image sets it).
    void *handle = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) throw LayerError("could not load " + library + ": " + dlerror());
    void *onLoad = dlsym(handle, "JNI_OnLoad");
    if (!onLoad) throw LayerError(library + " has no JNI_OnLoad");
    base = static_cast<char *>(onLoad) - Helper("JNI_OnLoad");
    {
        Entered first;  // starts the runtime
    }

    struct sigaction action{};
    action.sa_sigaction = Report;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGABRT, &action, nullptr);
    // For finding faults: the runtime's own SIGSEGV handler turns a null access in the game's code into its
    // NullReferenceException, which this replaces, so only on request.
    if (getenv("HADES_AOT_SEGV")) sigaction(SIGSEGV, &action, nullptr);
    started = true;
    ReportUnhandledExceptions();

    LockGuard guard(Names::Lock());
    missing.clear();
    // A static class of the runtime's (System.Runtime.EH) has no MethodTable, so no T line: named only to reach its
    // methods, it is found when they are.
    std::set<const ClassName *> reached;
    for (MethodName *name : Names::Methods()) {
        std::string why = Names::Resolve(*name);
        if (!why.empty())
            missing.push_back("method " + name->Describe() + ": " + why);
        else
            reached.insert(&name->Owner());
    }
    for (ClassName *name : Names::Classes()) {
        if (!Names::Resolve(*name) && !reached.count(name))
            missing.insert(missing.begin(), "class " + name->FullName());
    }
    for (FieldName *name : Names::Fields()) {
        std::string why = Names::Resolve(*name);
        if (!why.empty()) missing.push_back("field " + name->Describe() + ": " + why);
    }
    std::sort(missing.begin(), missing.end());
    missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
}

std::vector<std::string> MissingNames() { return missing; }

// A game exception that reaches this program's frames stops the process here (EH.UnhandledExceptionFailFastViaClasslib,
// on its way to the abort Report names the stack of): the exception's class and message are written first. Reading
// them allocates nothing; the hook then goes on to the runtime's own code as a tail call.
namespace {
void *originalFailFast = nullptr;
using FailFast = void (*)(int32_t, Object *, void *, void *);

void WriteUnhandled(int32_t reason, Object *exception) {
    static const ClassName Exception{"mscorlib", "System", "Exception"};
    static const FieldName Message{Exception, "_message"};
    std::string text = "game exception reached the pilot's frames (this runtime stops the process): ";
    if (exception) {
        text += ClassOf(exception);
        try {
            text += ": " + Text(Message.Read<String *>(exception));
        } catch (const std::exception &) {
        }
    } else {
        text += "(none), reason " + std::to_string(reason);
    }
    text += "\n";
    (void)!write(2, text.data(), text.size());
}

void FailFastHook(int32_t reason, Object *exception, void *address, void *info) {
    WriteUnhandled(reason, exception);
    [[clang::musttail]] return reinterpret_cast<FailFast>(originalFailFast)(reason, exception, address, info);
}

// The other ways there, the exception second in each: EH.FailFastViaClasslib(reason, exception, address) and
// RuntimeExceptionHelpers.RuntimeFailFast(reason, exception, address, context).
void *originalViaClasslib = nullptr, *originalRuntimeFailFast = nullptr;
void ViaClasslibHook(int32_t reason, Object *exception, void *address) {
    WriteUnhandled(reason, exception);
    [[clang::musttail]] return reinterpret_cast<void (*)(int32_t, Object *, void *)>(originalViaClasslib)(
        reason, exception, address);
}
void RuntimeFailFastHook(int32_t reason, Object *exception, void *address, void *context) {
    WriteUnhandled(reason, exception);
    [[clang::musttail]] return reinterpret_cast<void (*)(int32_t, Object *, void *, void *)>(originalRuntimeFailFast)(
        reason, exception, address, context);
}
}  // namespace

// With HADES_AOT_GAMELOG set, the client's own log lines (ClientApplication.ThreadSafeAddLog, its connection's steps
// among them) are written to stderr as the game makes them.
void *originalAddLog = nullptr;
void WriteClientLog(String *line) {
    std::string text = "[client log] " + Text(line) + "\n";
    (void)!write(2, text.data(), text.size());
}
void AddLogHook(Object *app, String *line, const MethodInfo *method) {
    WriteClientLog(line);
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, String *, const MethodInfo *)>(originalAddLog)(
        app, line, method);
}

void ReportUnhandledExceptions() {
    if (getenv("HADES_AOT_GAMELOG")) {
        static const ClassName Application{"client_lib", "client_lib", "ClientApplication"};
        static const MethodName AddLog{Application, "ThreadSafeAddLog", 1};
        HookAddress(AddLog, reinterpret_cast<void *>(&AddLogHook), &originalAddLog);
    }
    static const ClassName EH{"System.Private.CoreLib", "System.Runtime", "EH"};
    static const MethodName UnhandledFailFast{EH, "UnhandledExceptionFailFastViaClasslib", 4};
    static const MethodName ViaClasslib{EH, "FailFastViaClasslib", 3};
    static const ClassName Helpers{"System.Private.CoreLib", "System", "RuntimeExceptionHelpers"};
    static const MethodName RuntimeFailFast{Helpers, "RuntimeFailFast", 4};
    try {
        HookAddress(UnhandledFailFast, reinterpret_cast<void *>(&FailFastHook), &originalFailFast);
        HookAddress(ViaClasslib, reinterpret_cast<void *>(&ViaClasslibHook), &originalViaClasslib);
        HookAddress(RuntimeFailFast, reinterpret_cast<void *>(&RuntimeFailFastHook), &originalRuntimeFailFast);
    } catch (const LayerError &error) {
        std::fprintf(stderr, "the game's exceptions will not be named: %s\n", error.what());
    }
}

void *RuntimeState::threadCurrent() const {
    auto get = At<char *(*)(void *)>(Helper("TlsGetAddr"));
    char *thread = get(At<void *>(Helper("ThreadTlsIndex")));
    uint32_t flags;
    std::memcpy(&flags, thread + 64, sizeof flags);
    return (flags & 1) ? thread : nullptr;
}
int64_t RuntimeState::gcUsedSize() const {
    static const ClassName Gc{"mscorlib", "System", "GC"};
    static const MethodName GetTotalMemory{Gc, "GetTotalMemory", 1};
    return RunStatic<int64_t>(GetTotalMemory, false);
}
int64_t RuntimeState::gcHeapSize() const { return gcUsedSize(); }
const RuntimeState &Runtime() {
    static const RuntimeState state;
    return state;
}

Object *NewDelegate(const Class &type, const MethodInfo *method) {
    return NewDelegate(type.str(), const_cast<MethodInfo *>(method));
}

void Collect() {
    static const ClassName Gc{"mscorlib", "System", "GC"};
    static const MethodName GetTotalMemory{Gc, "GetTotalMemory", 1};
    RunStatic<int64_t>(GetTotalMemory, true);
}

// ---- Handles --------------------------------------------------------------------------------------------------------

namespace {
uintptr_t NewHandle(Object *object, int type) {
    Entered inside;
    return At<uintptr_t (*)(Object *, int)>(Helper("RhHandleAlloc"))(object, type);
}
void FreeHandle(uintptr_t handle) {
    Entered inside;
    At<void (*)(uintptr_t)>(Helper("RhHandleFree"))(handle);
}
Object *Target(uintptr_t handle) { return handle ? *reinterpret_cast<Object **>(handle) : nullptr; }
constexpr int Weak = 0, Strong = 2, Pinned = 3;
}  // namespace

Handle::Handle(Object *object) : handle_(object ? NewHandle(object, Pinned) : 0) {}
Handle &Handle::operator=(Handle &&other) noexcept {
    if (this != &other) {
        if (handle_) FreeHandle(handle_);
        handle_ = std::exchange(other.handle_, 0);
    }
    return *this;
}
Handle::~Handle() {
    if (handle_) FreeHandle(handle_);
}
Object *Handle::Get() const { return Target(handle_); }

WeakHandle::WeakHandle(Object *object) : handle_(object ? NewHandle(object, Weak) : 0) {}
WeakHandle &WeakHandle::operator=(WeakHandle &&other) noexcept {
    if (this != &other) {
        if (handle_) FreeHandle(handle_);
        handle_ = std::exchange(other.handle_, 0);
    }
    return *this;
}
WeakHandle::~WeakHandle() {
    if (handle_) FreeHandle(handle_);
}
Object *WeakHandle::Get() const {
    Entered inside;
    return Target(handle_);
}

detail::RefSlot::RefSlot(Object *object) : handle(NewHandle(object, Strong)) {}
detail::RefSlot::~RefSlot() { FreeHandle(handle); }

// ---- Threads and calls ----------------------------------------------------------------------------------------------

namespace {
// The thread's real mode (the runtime's own record): depth says only that an Entered is open somewhere below.
bool Managed() { return InManagedMode(); }

char *CurrentThread() {
    auto get = At<char *(*)(void *)>(Helper("TlsGetAddr"));
    return get(At<void *>(Helper("ThreadTlsIndex")));
}

// The frame as RhpPInvoke fills it (index.py, pinvoke_helpers): FP, return address, thread, flags (PTFF_SAVE_SP), SP;
// then x19 to x28, inside the range the collector scans (from SP up), for addresses held only in registers.
__attribute__((noinline)) void LeaveManagedMode(uintptr_t *frame, char *thread) {
    uintptr_t sp;
    asm volatile("mov %0, sp" : "=r"(sp));
    frame[0] = (uintptr_t)__builtin_frame_address(0);
    frame[1] = (uintptr_t)__builtin_return_address(0);
    frame[2] = (uintptr_t)thread;
    frame[3] = 0x400;  // PTFF_SAVE_SP
    frame[4] = sp;
    asm volatile(
        "stp x19, x20, [%0]\n"
        "stp x21, x22, [%0, #16]\n"
        "stp x23, x24, [%0, #32]\n"
        "stp x25, x26, [%0, #48]\n"
        "stp x27, x28, [%0, #64]\n"
        :
        : "r"(frame + 5)
        : "memory");
    __atomic_store_n(reinterpret_cast<uintptr_t **>(thread + 72), frame, __ATOMIC_SEQ_CST);
}

bool CollectionWaiting() { return __atomic_load_n(At<uint32_t *>(Helper("TrapThreads")), __ATOMIC_ACQUIRE) != 0; }
}  // namespace

Blocking::Blocking() {
    if (!started || !Managed()) return;
    thread_ = CurrentThread();
    LeaveManagedMode(frame_, thread_);
}

Blocking::~Blocking() {
    if (!thread_) return;
    __atomic_store_n(reinterpret_cast<uintptr_t **>(thread_ + 72), (uintptr_t *)nullptr, __ATOMIC_SEQ_CST);
    if (CollectionWaiting()) At<void (*)(uintptr_t *)>(Helper("WaitForGC2"))(frame_);
}

bool ThreadIsManaged() { return started && Managed(); }

void SafePoint() {
    if (!started || !Managed() || !CollectionWaiting()) return;
    Blocking pause;
}

void Sleep(std::chrono::nanoseconds length) {
    Blocking waiting;
    std::this_thread::sleep_for(length);
}

// In managed mode inside Blocking.
int PollFor(pollfd *waits, nfds_t count, std::chrono::milliseconds timeout) {
    Blocking waiting;
    auto end = std::chrono::steady_clock::now() + timeout;
    while (true) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
        int result = poll(waits, count, (int)std::max<int64_t>(0, left.count()));
        if (!(result == -1 && errno == EINTR)) return result;
    }
}

void Invoke(const std::function<void()> &code) {
    Entered inside;
    code();
}

// ---- Values ---------------------------------------------------------------------------------------------------------

namespace {
const ClassName ObjectClass{"mscorlib", "System", "Object"};
const ClassName StringClass{"mscorlib", "System", "String"};
}  // namespace

String *NewString(std::string_view text) {
    // UTF-8 to UTF-16, into a string the allocator makes as it makes arrays (the length, then the characters).
    std::u16string wide;
    for (size_t i = 0; i < text.size();) {
        auto c = (unsigned char)text[i];
        uint32_t code = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) code = c & (0x3F >> extra);
        for (int k = 1; k <= extra && i + k < text.size(); k++) code = (code << 6) | (text[i + k] & 0x3F);
        i += 1 + extra;
        if (code >= 0x10000) {
            code -= 0x10000;
            wide += (char16_t)(0xD800 + (code >> 10));
            wide += (char16_t)(0xDC00 + (code & 0x3FF));
        } else {
            wide += (char16_t)code;
        }
    }
    Entered inside;
    // RhNewString, not RhpNewArray: a string's size is not an array's (index.py).
    auto *made =
        At<String *(*)(ClassInfo *, intptr_t)>(Helper("RhNewString"))(StringClass.Info(), (intptr_t)wide.size());
    if (!made) throw LayerError("could not make a string");
    std::memcpy(made->chars, wide.data(), wide.size() * sizeof(char16_t));
    return made;
}

std::string Text(String *text) {
    if (!text) return {};
    std::string out;
    for (int i = 0; i < text->length; i++) {
        uint32_t c = text->chars[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < text->length) {
            uint32_t low = text->chars[i + 1];
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i++;
            }
        }
        if (c < 0x80) {
            out += (char)c;
        } else if (c < 0x800) {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += (char)(0xE0 | (c >> 12));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        } else {
            out += (char)(0xF0 | (c >> 18));
            out += (char)(0x80 | ((c >> 12) & 0x3F));
            out += (char)(0x80 | ((c >> 6) & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

ByteArray *NewBytes(const void *data, size_t size) {
    Entered inside;
    auto *array = At<ByteArray *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(
        At<ClassInfo *>(Helper("ByteArrayType")), (intptr_t)size);
    if (!array) throw LayerError("could not make a byte array");
    if (size) std::memcpy(array->m_Items, data, size);
    return array;
}

std::vector<uint8_t> Bytes(ByteArray *array) {
    if (!array) return {};
    return {array->m_Items, array->m_Items + array->capacity};
}

std::string ClassOf(Object *object) {
    if (!object) return "null";
    std::string name = TypeName(object->klass);
    if (!name.empty()) return name;
    char text[48];
    std::snprintf(text, sizeof text, "(type at %#lx)", (unsigned long)((uintptr_t)object->klass - Base()));
    return text;
}

std::string ShortClassOf(Object *object) {
    std::string name = ClassOf(object);
    size_t cut = name.find_last_of(".+");
    return cut == std::string::npos ? name : name.substr(cut + 1);
}

std::optional<int> IntFieldOf(Object *object, std::string_view name) {
    if (!object) return std::nullopt;
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        auto found = index.fields.find({TypeName(info), std::string(name)});
        if (found == index.fields.end()) continue;
        if (found->second.kind != "instance" || found->second.type != "System.Int32") return std::nullopt;
        int value;
        std::memcpy(&value, (char *)object + found->second.where, sizeof value);
        return value;
    }
    return std::nullopt;
}

bool IsA(Object *object, const ClassName &type) {
    if (!object) return false;
    const ClassInfo *wanted = type.Info();
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        if (info == wanted) return true;
        const MethodTableView *mt = View(info);
        auto *interfaces = (const ClassInfo *const *)&mt->vtable[mt->vtableSlots];
        for (int i = 0; i < mt->interfaces; i++) {
            if (interfaces[i] == wanted) return true;
        }
    }
    return false;
}

std::string EnumName(const ClassName &type, int value) {
    auto found = index.enumNames.find({type.FullName(), value});
    return found == index.enumNames.end() ? std::to_string(value) : found->second;
}

void SetElement(Array<Object *> *array, size_t index, Object *value) {
    if (!array || index >= array->capacity) throw LayerError("array index out of range");
    Entered inside;
    FieldName::AssignReference(&array->m_Items[index], value);
}

// A base size counts the header word before the object (its sync block) and the MethodTable pointer.
int32_t ValueSize(const ClassName &type) { return (int32_t)View(type.Info())->baseSize - 16; }

// The offsets are the index's (index.py), read off the collections' own code.
Refs SortedListValues(Object *sorted) {
    if (!sorted) throw LayerError("a sorted list is null");
    Entered inside;
    int size = *reinterpret_cast<int32_t *>((char *)sorted + Helper("SortedListSizeField"));
    Refs items;
    items.reserve(size > 0 ? size : 0);
    // Read again for each: making a reference may collect, which moves the array.
    for (int i = 0; i < size; i++) {
        auto *values = *reinterpret_cast<Array<Object *> **>((char *)sorted + Helper("SortedListValuesField"));
        if (!values || i >= (int)values->capacity) break;
        items.emplace_back(values->m_Items[i]);
    }
    return items;
}

std::vector<int> IntHashSetValues(Object *set) {
    if (!set) throw LayerError("a set is null");
    struct Entry {
        int32_t hashCode, next, value;
    };
    Entered inside;
    auto *entries = *reinterpret_cast<Array<Entry> **>((char *)set + Helper("IntHashSetEntriesField"));
    int count = *reinterpret_cast<int32_t *>((char *)set + Helper("IntHashSetCountField"));
    std::vector<int> values;
    for (int i = 0; entries && i < count && i < (int)entries->capacity; i++) {
        if (entries->m_Items[i].next >= -1) values.push_back(entries->m_Items[i].value);
    }
    return values;
}

namespace {
const ClassName MemoryStream{"mscorlib", "System.IO", "MemoryStream"};
// The trimmer kept only the constructors the game calls itself: (buffer, index, count, writable, publiclyVisible),
// (stream, encoding, leaveOpen).
const MethodName StreamOverBytes{
    MemoryStream, ".ctor", {"System.Byte[]", "System.Int32", "System.Int32", "System.Boolean", "System.Boolean"}};
const ClassName BinaryReader{"mscorlib", "System.IO", "BinaryReader"};
const MethodName ReaderOverStream{
    BinaryReader, ".ctor", {"System.IO.Stream", "System.Text.Encoding", "System.Boolean"}};

// The encoding the game's own readers get (LogicCarrierAIHandler.LoadFromFB's): a static, after its class's static
// constructor has run.
Object *ReaderEncoding() {
    Entered inside;
    uintptr_t nonGc = Helper("EncodingNonGcBase");
    At<void (*)(void *, void *)>(Helper("EnsureClassConstructor"))(At<char *>(nonGc) - 8, At<void *>(nonGc));
    char *statics = *At<char **>(Helper("EncodingGcCell"));
    return *reinterpret_cast<Object **>(statics + Helper("EncodingOffset"));
}
}  // namespace

void Names::StreamOverAllBytes(Object *stream, ByteArray *bytes, const MethodInfo *) {
    StreamOverBytes.As<void>()[stream](bytes, 0, bytes ? (int)bytes->capacity : 0, true, false);
}
void Names::ReaderOverUtf8(Object *reader, Object *stream, const MethodInfo *) {
    ReaderOverStream.As<void>()[reader](stream, ReaderEncoding(), false);
}

Object *NewBinaryReader(const std::vector<uint8_t> &bytes) {
    Object *stream = nullptr;
    return NewBinaryReader(bytes, &stream);
}

Object *NewBinaryReader(const std::vector<uint8_t> &bytes, Object **stream) {
    Entered inside;
    Object *array = NewBytes(bytes);
    *stream = MemoryStream.Get().CreateNewInstance();
    StreamOverBytes.As<void>()[*stream](array, 0, (int)bytes.size(), false, true);
    Object *reader = BinaryReader.Get().CreateNewInstance();
    ReaderOverStream.As<void>()[reader](*stream, ReaderEncoding(), false);
    return reader;
}

int64_t StreamPosition(Object *memoryStream) {
    static const MethodName GetPosition{MemoryStream, "get_Position", 0};
    return Run<int64_t>(GetPosition, memoryStream);
}

namespace {
const MethodName NewMemoryStream{MemoryStream, ".ctor", {"System.Int32"}};
const MethodName StreamToArray{MemoryStream, "ToArray", 0};
const ClassName BinaryWriter{"mscorlib", "System.IO", "BinaryWriter"};
const MethodName WriteUInt16{BinaryWriter, "Write", {"System.UInt16"}};
}  // namespace

// As TcpConnection.GetSendStream packs a message: a MemoryStream, a BinaryWriter over it made as the game's code makes
// one (the build has no constructor of its own: the index's field offsets), the type, the package. BinaryWriter
// buffers nothing a MemoryStream needs flushing for.
std::vector<uint8_t> PackWith(uint16_t type, const std::function<void(Object *)> &package) {
    Entered inside;
    Object *stream = MemoryStream.Get().CreateNewInstance();
    NewMemoryStream.As<void>()[stream](0);
    Object *writer = BinaryWriter.Get().CreateNewInstance();
    FieldName::AssignReference(reinterpret_cast<Object **>((char *)writer + Helper("BinaryWriterStreamField")), stream);
    FieldName::AssignReference(reinterpret_cast<Object **>((char *)writer + Helper("BinaryWriterEncodingField")),
                               ReaderEncoding());
    *reinterpret_cast<uint8_t *>((char *)writer + Helper("BinaryWriterFastUtf8Field")) = 1;
    WriteUInt16.As<void>()[writer](type);
    package(writer);
    return Bytes(StreamToArray.As<ByteArray *>()[stream]());
}

// As List<int>'s constructor and Add would make it: its own MethodTable, _items a new int[] holding the values, _size
// their count (both the index's: List`1<System.Int32>, found where the game passes a new one, and System.Int32[]).
Object *NewIntList(const std::vector<int> &values) {
    auto list = index.generics.find("System.Collections.Generic.List`1<System.Int32>");
    auto array = index.generics.find("System.Int32[]");
    if (list == index.generics.end() || array == index.generics.end()) {
        throw LayerError("the index has no List`1<System.Int32> or System.Int32[] (index.py finds them)");
    }
    Entered inside;
    auto *made = At<List<Object *> *(*)(ClassInfo *)>(Helper("RhpNewFast"))(At<ClassInfo *>(list->second.first));
    auto *items = At<Array<int32_t> *(*)(ClassInfo *, intptr_t)>(Helper("RhpNewArray"))(
        At<ClassInfo *>(array->second.first), (intptr_t)values.size());
    if (!made || !items) throw LayerError("could not make a list of ints");
    if (!values.empty()) std::memcpy(items->m_Items, values.data(), values.size() * sizeof(int32_t));
    FieldName::AssignReference((Object **)&made->items, (Object *)items);
    made->size = (int32_t)values.size();
    return made;
}
// As the game's code makes one (List<T>'s constructor inlined): its own MethodTable, _items the shared empty array.
List<Object *> *NewList(const ClassName &element) {
    std::string type = "System.Collections.Generic.List`1<" + element.FullName() + ">";
    auto found = index.generics.find(type);
    if (found == index.generics.end() || !found->second.second) {
        throw LayerError("the index has no " + type + " (index.py finds those the game's constructors make)");
    }
    Entered inside;
    auto *list = At<List<Object *> *(*)(ClassInfo *)>(Helper("RhpNewFast"))(At<ClassInfo *>(found->second.first));
    FieldName::AssignReference((Object **)&list->items, At<Object *>(found->second.second));
    return list;
}

// ---- Hooks and virtual calls ----------------------------------------------------------------------------------------

// A method hooked again gets the new hook in front: its `original` is the earlier hook, and the jump And64InlineHook
// wrote at the method's start (ldr x17, #8; br x17; its target, after a nop when that aligns it) is pointed at the new
// one, its target swapped in one aligned store. The NativeAOT build needs that where two parts of the pilot want one
// method (tap's recording and crypto.cpp's Decrypt; tap's reconnect and callbacks_aot.cpp's).
void HookAddress(const MethodName &method, void *replacement, void **original) {
    static std::mutex lock;
    static std::map<void *, void *> hooked;  // the method's code -> its front hook
    LockGuard guard(lock);
    void *code = method.Code();
    auto found = hooked.find(code);
    if (found != hooked.end()) {
        auto *words = static_cast<uint32_t *>(code);
        if (words[0] == 0xD503201F) words++;  // nop
        if (words[0] != 0x58000051 || words[1] != 0xD61F0220 || reinterpret_cast<uintptr_t>(words + 2) % 8 ||
            *reinterpret_cast<void **>(words + 2) != found->second) {
            throw LayerError("method " + method.Describe() + " is hooked already, in a way this layer cannot chain");
        }
        *original = found->second;
        __atomic_store_n(reinterpret_cast<void **>(words + 2), replacement, __ATOMIC_SEQ_CST);
        found->second = replacement;
        return;
    }
    *original = nullptr;
    A64HookFunction(code, replacement, original);
    if (!*original) throw LayerError("could not hook method " + method.Describe());
    hooked[code] = replacement;
}

void *ValueMethodCode(const MethodName &method) {
    auto *code = static_cast<const uint32_t *>(method.Code());
    if (code[0] != 0x91002000 || (code[1] & 0xFC000000) != 0x14000000) return method.Code();  // add x0, x0, #8; b
    int32_t offset = (int32_t)(code[1] << 6) >> 6;
    return (void *)(reinterpret_cast<uintptr_t>(&code[1]) + (intptr_t)offset * 4);
}

namespace {
const ClassName SystemObject{"mscorlib", "System", "Object"};
const ClassName SystemDelegate{"mscorlib", "System", "Delegate"};
// What the game's code calls after allocating a delegate (its delegate initialiser stubs, 66253 0xcbb978).
const MethodName InitializeClosedInstance{
    SystemDelegate, "InitializeClosedInstance", {"System.Object", "System.IntPtr"}};

ClassInfo *TypeOrInstantiation(const std::string &type) {
    if (ClassInfo *info = TypeInfo(type)) return info;
    auto found = index.generics.find(type);
    if (found == index.generics.end()) {
        throw LayerError("the index has no type " + type + " (index.py lists the instantiations the game makes)");
    }
    return At<ClassInfo *>(found->second.first);
}

// The vtable slot of one of base's methods, as described at NewDerived.
int SlotOf(const ClassName &base, const Override &method) {
    const MethodTableView *mt = View(base.Info());
    auto codesOf = [&](const std::string &type) {
        std::set<const void *> codes;
        auto found = index.methods.find(type);
        if (found == index.methods.end()) return codes;
        for (const MethodEntry &entry : found->second) {
            if (!entry.isStatic && entry.name == method.method && (int)entry.parameters.size() == method.parameters) {
                codes.insert(At<void *>(entry.address));
            }
        }
        return codes;
    };
    std::set<const void *> own = codesOf(base.FullName());
    // The game's classes derived from base directly, with their own code for the method.
    std::vector<std::pair<const MethodTableView *, std::set<const void *>>> derived;
    for (const auto &[name, address] : index.types) {
        const ClassInfo *info = At<const ClassInfo *>(address);
        if (Parent(info) != base.Info()) continue;
        std::set<const void *> codes = codesOf(name);
        if (!codes.empty()) derived.emplace_back(View(info), std::move(codes));
    }
    if (own.empty() && derived.empty()) {
        throw LayerError("neither " + base.FullName() + " nor a class of the game derived from it has code for " +
                         method.method);
    }
    std::vector<int> slots;
    for (int slot = 0; slot < mt->vtableSlots; slot++) {
        if (!own.empty() && !own.count(mt->vtable[slot])) continue;
        bool all = true;
        for (const auto &[other, codes] : derived)
            all = all && slot < other->vtableSlots && codes.count(other->vtable[slot]);
        if (all) slots.push_back(slot);
    }
    if (slots.size() != 1) {
        throw LayerError(std::to_string(slots.size()) + " vtable slots of " + base.FullName() + " could be " +
                         method.method);
    }
    return slots[0];
}
}  // namespace

Object *NewDelegate(const std::string &type, void *code, Object *target) {
    ClassInfo *info = TypeOrInstantiation(type);
    Entered inside;
    Object *made = At<Object *(*)(ClassInfo *)>(Helper("RhpNewFast"))(info);
    if (!target) target = SystemObject.Get().CreateNewInstance();
    InitializeClosedInstance.As<void>()[made](target, code);
    return made;
}

Object *NewDerived(const ClassName &base, const std::vector<Override> &overrides) {
    static std::mutex lock;
    static std::map<std::vector<std::pair<std::string, const void *>>, ClassInfo *> made;
    std::vector<std::pair<std::string, const void *>> key{{base.FullName(), nullptr}};
    for (const Override &o : overrides) key.emplace_back(o.method, o.code);
    ClassInfo *derived;
    {
        LockGuard guard(lock);
        auto found = made.find(key);
        if (found != made.end()) {
            derived = found->second;
        } else {
            const MethodTableView *mt = View(base.Info());
            std::vector<int> slots;
            for (const Override &o : overrides) slots.push_back(SlotOf(base, o));
            // The copy takes what lies before the MethodTable (the collector's GCDesc for a class with references) and
            // after its vtable and interface map (the optional fields the flags say it has), more than either needs.
            constexpr size_t before = 512, after = 256;
            size_t table = offsetof(MethodTableView, vtable) + sizeof(void *) * (mt->vtableSlots + mt->interfaces);
            auto *copy = static_cast<char *>(::operator new(before + table + after, std::align_val_t(16)));
            std::memcpy(copy, reinterpret_cast<const char *>(mt) - before, before + table + after);
            auto *view = reinterpret_cast<MethodTableView *>(copy + before);
            view->related = mt;
            view->hashCode ^= 0x5a5a5a5a;
            for (size_t i = 0; i < overrides.size(); i++) view->vtable[slots[i]] = overrides[i].code;
            derived = reinterpret_cast<ClassInfo *>(view);
            made.emplace(key, derived);
        }
    }
    Entered inside;
    return At<Object *(*)(ClassInfo *)>(Helper("RhpNewFast"))(derived);
}

VirtualMethod Virtual(Object *object, const MethodName &method) {
    if (!object) throw LayerError("virtual call of " + method.Describe() + " on a null object");
    // By name, on the object's class and up.
    for (const ClassInfo *info = object->klass; info; info = Parent(info)) {
        std::string type = TypeName(info);
        if (type.empty()) continue;
        if (const MethodEntry *entry = Names::Find(type, method, nullptr)) return {nullptr, At<void *>(entry->address)};
        if (info == method.Owner().Info()) break;
    }
    // Through the vtable slot the declared method's code has in its own class.
    void *declared = method.Code();
    const MethodTableView *owner = View(method.Owner().Info());
    for (int slot = 0; slot < owner->vtableSlots; slot++) {
        if (owner->vtable[slot] != declared) continue;
        const MethodTableView *mt = View(object->klass);
        if (slot < mt->vtableSlots) return {nullptr, mt->vtable[slot]};
    }
    throw LayerError("no implementation of " + method.Describe() + " found for " + ClassOf(object));
}

}  // namespace hades::game
