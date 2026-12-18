#include "game_internal.hpp"

namespace hades::game {

namespace detail {

Index index;
char *base = nullptr;
bool started = false;

uintptr_t Helper(const char *name) {
    auto found = index.helpers.find(name);
    if (found == index.helpers.end()) throw LayerError(std::string("the name index lacks the helper ") + name);
    return found->second;
}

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

}  // namespace detail

namespace {

// ---- The name index -------------------------------------------------------------------------------------------------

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

}  // namespace hades::game
