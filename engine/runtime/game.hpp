// The native layer on the game's NativeAOT build (Android 6.625.0 build 66253 onward, libHs.App.Android.so): the same
// API as layer/game.hpp (IL2CPP, through BNM), so the pilot's code builds against either (Makefile, `aot`).
//
// There is no runtime API to ask for names here. pipeline/name-index/index.py writes a name index from the library's
// own reflection metadata and maps (types, methods with code addresses, field offsets, constants, runtime helpers), and
// Start loads it. Every ClassName, MethodName and FieldName the pilot declares is resolved against it at start; the
// ones the build lacks are listed (MissingNames) and fail when used, so the pilot can run what it can.
//
// How it differs from the IL2CPP layer, all inside this layer:
//   - objects have one header word, the MethodTable (ClassInfo here); arrays keep their data at 16, strings at 12;
//   - calls into the game enter the runtime as an exported entry point does (a reverse P/Invoke frame);
//   - the collector scans stacks conservatively (DOTNET_gcConservative=1, set by Start): it cannot walk through the
//     pilot's frames. It scans a thread's stack only while the thread is in managed mode (inside Entered, or in a hook
//     the game called): an address in a local of a thread in native mode is no root, and a collection another thread
//     makes moves or frees its object (shown, tests-aot/diagnostics.cpp). So a thread that works with game objects
//     stays in managed mode for its whole life (GameThread does it; each program's main holds an Entered), and since
//     the collector can stop such a thread only in the game's code, it blocks only inside Blocking (a P/Invoke
//     transition: Sleep, LockGuard, PollFor do it), and calls SafePoint in long work of its own;
//   - the game's exceptions cannot be caught across the pilot's frames on this runtime: one aborts the process,
//     reported with the stack named from the index (Invoke still catches the pilot's own std::exceptions);
//   - methods have no MethodInfo: a hook's replacement still gets one argument more, always null, and passes it on.
#pragma once

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace hades::game {

// A MethodTable. Opaque: the layer reads it.
struct ClassInfo;
// IL2CPP's method descriptor, which this runtime does not have: always null.
struct MethodInfo;
struct FieldInfo;

struct Object {
    ClassInfo *klass;  // the MethodTable
};

template <typename T>
struct Array : Object {
    uint32_t capacity;  // the length
    uint32_t padding_;
    T m_Items[0];  // at 16 on arm64
    T *GetData() { return m_Items; }
};

struct String : Object {
    int32_t length;
    char16_t chars[0];
};

template <typename T>
struct List : Object {
    Array<T> *items;
    int32_t size;
    int32_t version;
};

using ByteArray = Array<uint8_t>;

struct LayerError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct GameException : std::runtime_error {
    GameException(std::string className, const std::string &text)
        : std::runtime_error(text), className(std::move(className)) {}
    std::string className;
};

// LogicWaypoint's size as this runtime lays it out (the pilot keeps copies of it), checked at use: its fields end with
// m_position (8 bytes) at 28.
inline constexpr size_t WaypointSize = 0x28;

// ---- The runtime ----------------------------------------------------------------------------------------------------

// Loads the library and its name index (index.py's names.tsv), starts the runtime on the calling thread and resolves
// every declared name. Once per process. Throws LayerError when the library, the index or the runtime fail; missing
// names are listed, not fatal (MissingNames).
void Start(const std::string &library, const std::string &index);
// The declared names the build lacks, as "class: member" lines, after Start.
std::vector<std::string> MissingNames();
// A full collection.
void Collect();
// The name of the method holding a code address, for reports ("?" when unknown).
std::string NameOfCode(uintptr_t address);
// The library's load address.
uintptr_t Base();

// While one is alive, the calling thread is inside the runtime (managed mode). Nested ones are free. Every call into
// the game holds one; the layer's own operations do.
class Entered {
public:
    Entered();
    ~Entered();
    Entered(const Entered &) = delete;
    Entered &operator=(const Entered &) = delete;

private:
    void *frame_[2] = {nullptr, nullptr};
    bool entered_ = false;
};

// ---- Objects kept in this program's memory --------------------------------------------------------------------------

// A game object kept in this program's own memory (a list, a member): a normal GC handle, read again at each use, so
// the collector may move the object and the handle follows it. Copies share the handle; the last one frees it. It also
// keeps the object alive. An address may live in a local variable (the collector scans stacks conservatively and moves
// nothing it finds there), but never in this program's heap without one of these.
namespace detail {
struct RefSlot {
    explicit RefSlot(Object *object);
    ~RefSlot();
    RefSlot(const RefSlot &) = delete;
    RefSlot &operator=(const RefSlot &) = delete;
    uintptr_t handle;
};
}  // namespace detail

template <typename T = Object>
class RefTo {
public:
    RefTo() = default;
    RefTo(T *object) : slot_(object ? std::make_shared<detail::RefSlot>(object) : nullptr) {}
    T *Get() const { return slot_ ? *reinterpret_cast<T *const *>(slot_->handle) : nullptr; }
    operator T *() const { return Get(); }
    T *operator->() const { return Get(); }
    template <typename U>
    U *As() const {
        return (U *)Get();
    }

private:
    std::shared_ptr<detail::RefSlot> slot_;
};

using Ref = RefTo<Object>;
using Refs = std::vector<Ref>;
// What a container of the pilot keeps for a value read from the game: a RefTo for an object, the value otherwise.
template <typename V>
struct StoredOf {
    using type = V;
};
template <typename T>
    requires std::is_base_of_v<Object, T>
struct StoredOf<T *> {
    using type = RefTo<T>;
};
template <typename V>
using Stored = typename StoredOf<V>::type;

// An argument as the game's code takes it: a RefTo as the object's address now, anything else as it is. Every call
// into the game passes its arguments through this, so a RefTo can be passed where an object is expected.
template <typename A>
struct PassedAs {
    static A Pass(const A &a) { return a; }
};
template <typename T>
struct PassedAs<RefTo<T>> {
    static T *Pass(const RefTo<T> &a) { return a.Get(); }
};
template <typename A>
auto Pass(const A &a) {
    return PassedAs<A>::Pass(a);
}

// ---- Names ----------------------------------------------------------------------------------------------------------

class Class;
template <typename R>
class Method;

// A method found through a Class (GetMethod) or a MethodName (Get), as BNM's MethodBase: cast<R>() is the call.
class MethodBase {
public:
    MethodBase() = default;
    MethodBase(void *code, std::string describe) : code_(code), describe_(std::move(describe)) {}
    bool IsValid() const { return code_ != nullptr; }
    template <typename R>
    Method<R> cast() const {
        if (!code_) throw std::runtime_error("call of a method not found: " + describe_);
        return Method<R>(code_);
    }
    // A generic method for type arguments. NativeAOT compiled each generic method for the arguments the game uses,
    // and shared code for reference types takes a context this layer cannot make: refused, as a LayerError.
    MethodBase GetGeneric(const std::vector<Class> &arguments) const;

private:
    void *code_ = nullptr;
    std::string describe_;
};

// A resolved class, as BNM::Class is used by the pilot and its tests.
class Class {
public:
    Class() = default;
    explicit Class(ClassInfo *info) : info_(info) {}
    // The object's class, as BNM::Class(object).
    explicit Class(Object *object);
    // A generic definition by its full name (System.Collections.Generic.List`1), for GetGeneric.
    static Class Definition(std::string name) {
        Class made;
        made.definition_ = std::move(name);
        return made;
    }
    ClassInfo *GetClass() const { return info_; }
    bool IsValid() const { return info_ != nullptr; }
    // A new object, uninitialised (RhpNewFast): as BNM's CreateNewInstance, its constructor is the caller's to run.
    Object *CreateNewInstance() const;
    // A new object with its parameterless constructor run, when the build has one compiled (else as above); a
    // List`1's _items an empty array of its element type, as its constructor leaves it.
    Object *CreateNewObjectParameters() const;
    std::string str() const;

    // The definition's instantiation for these type arguments: the build's own MethodTable for it, found by its
    // definition and arguments among the MethodTables the game's code made (none for one the game never uses).
    Class GetGeneric(const std::vector<Class> &arguments) const;
    // The class's method by name and parameter count, among the code its MethodTable reaches (its vtable and its
    // interfaces' implementations: how an instantiation's own copy is told from the others'), then its parents', then
    // by name alone where the build has one such method.
    MethodBase GetMethod(const std::string &name, int parameters) const;
    Class ToClass() const { return *this; }
    // A new array of this element type (its MethodTable found as GetGeneric's are).
    template <typename T>
    Array<T> *NewArray(size_t length) const {
        return (Array<T> *)NewArrayOf(length);
    }
    Object *NewArrayOf(size_t length) const;

private:
    Class Instantiate(const std::vector<Class> &arguments) const;
    ClassInfo *info_ = nullptr;
    std::string definition_;
};

class ClassName {
public:
    ClassName(const char *assembly, const char *space, const char *name);
    ClassName(const ClassName &outer, const char *name);
    ClassName(ClassName &&outer, const char *name) = delete;
    ClassName(const ClassName &) = delete;
    ClassName &operator=(const ClassName &) = delete;

    Class Get() const;
    ClassInfo *Info() const { return Get().GetClass(); }
    std::string Describe() const;
    // The type's full name as the index writes it (Logic.LogicSolarSystem, outer+Inner).
    std::string FullName() const;
    // Runs the class's static constructor now if it has not run (the index's S lines), as the IL2CPP layer's does.
    void Initialise() const;

private:
    friend struct Names;
    const ClassName *outer_ = nullptr;
    const char *assembly_, *space_, *name_;
    mutable ClassInfo *class_ = nullptr;
};

// A bound method: Call through operator[] with `this`, or operator() for a static method, as BNM's Method<R>.
template <typename R>
class Method {
public:
    explicit Method(void *code) : code_(code) {}
    struct Bound {
        void *code;
        Object *self;
        template <typename... Args>
        R operator()(Args... args) const {
            return Direct(Pass(args)...);
        }
        template <typename... P>
        R Direct(P... passed) const {
            // A game exception cannot cross the pilot's frames here (it aborts the process), so the commonest one, a
            // method called on null, is refused before the call, as the exception IL2CPP's layer would bring back.
            if (!self)
                throw GameException("System.NullReferenceException",
                                    "Object reference not set to an instance of an object.");
            Entered inside;
            // `code` is resolved when the library loads.
            // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
            return ((R (*)(Object *, P..., const MethodInfo *))code)(self, passed..., nullptr);
        }
    };
    // As BNM's: binding also keeps the object in this Method, so a later operator() calls it on that object
    // (`auto tick = Tick.As<void>(); tick[system]; tick();`).
    Bound operator[](Object *self) {
        self_ = self;
        return {code_, self};
    }
    Bound operator[](const void *self) { return (*this)[(Object *)self]; }
    template <typename... Args>
    R operator()(Args... args) const {
        if (self_) return Bound{code_, self_}.Direct(Pass(args)...);
        return Direct(Pass(args)...);
    }
    template <typename... P>
    R Direct(P... passed) const {
        Entered inside;
        return ((R (*)(P..., const MethodInfo *))code_)(passed..., nullptr);
    }

private:
    void *code_;
    Object *self_ = nullptr;
};

class MethodName {
public:
    MethodName(const ClassName &owner, const char *name, int parameters);
    MethodName(ClassName &&owner, const char *name, int parameters) = delete;
    MethodName(ClassName &&owner, const char *name, std::vector<const char *> parameterTypes) = delete;
    MethodName(const ClassName &owner, const char *name, std::vector<const char *> parameterTypes);
    MethodName(const MethodName &) = delete;
    MethodName &operator=(const MethodName &) = delete;

    // The method's code; throws LayerError when the build lacks it.
    void *Code() const;
    template <typename R>
    Method<R> As() const {
        return Method<R>(Code());
    }
    // As BNM's MethodBase (throws LayerError when the build lacks it).
    MethodBase Get() const { return MethodBase(Code(), Describe()); }
    const MethodInfo *Info() const { return nullptr; }
    std::string Describe() const;
    void InitialiseClass() const {}
    const ClassName &Owner() const { return owner_; }
    const char *Name() const { return name_; }

private:
    friend struct Names;
    const ClassName &owner_;
    const char *name_;
    int parameters_;
    std::vector<const char *> parameterTypes_;
    mutable void *code_ = nullptr;
};

class FieldName {
public:
    FieldName(const ClassName &owner, const char *name);
    FieldName(ClassName &&owner, const char *name) = delete;
    FieldName(const FieldName &) = delete;
    FieldName &operator=(const FieldName &) = delete;

    bool IsStatic() const;
    std::string Describe() const;

    template <typename T>
    T Read(Object *instance) const {
        static_assert(std::is_trivially_copyable_v<T>);
        CheckWidth(sizeof(T), std::is_pointer_v<T>);
        T value;
        std::memcpy(&value, Address(instance), sizeof value);
        return value;
    }

    template <typename T>
    T Constant() const {
        static_assert(std::is_trivially_copyable_v<T>);
        int64_t value = ConstantValue();
        return (T)value;
    }

    template <typename T>
    void Write(Object *instance, T value) const {
        static_assert(std::is_trivially_copyable_v<T>);
        CheckWidth(sizeof(T), std::is_pointer_v<T>);
        if constexpr (std::is_pointer_v<T>) {
            AssignReference((Object **)Address(instance), (Object *)value);
        } else {
            std::memcpy(Address(instance), &value, sizeof value);
        }
    }

    // Stores a reference through the collector's write barrier (RhpAssignRef).
    static void AssignReference(Object **slot, Object *value);

private:
    friend struct Names;
    void *Address(Object *instance) const;
    int64_t ConstantValue() const;
    // With HADES_AOT_WIDTHS set: a read or write whose width differs from the field's declared type (the index's) is
    // written to stderr, once per field and width (the layout audit).
    void CheckWidth(size_t size, bool pointer) const;
    const ClassName &owner_;
    const char *name_;
    // Resolved: the kind (0 instance, 1 static with base pointer cell, 2 static at its own address, 3 constant).
    mutable int kind_ = -1;
    mutable uintptr_t where_ = 0;
    mutable int64_t value_ = 0;
    mutable std::string type_;  // the declared type, where the index gives it
};

// ---- Objects held from outside the game -----------------------------------------------------------------------------

// Keeps a game object alive and in place (a pinned GC handle) until destroyed.
class Handle {
public:
    Handle() = default;
    explicit Handle(Object *object);
    Handle(Handle &&other) noexcept : handle_(std::exchange(other.handle_, 0)) {}
    Handle &operator=(Handle &&other) noexcept;
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    ~Handle();

    Object *Get() const;
    template <typename T>
    T *As() const {
        return (T *)Get();
    }
    explicit operator bool() const { return handle_ != 0; }

private:
    uintptr_t handle_ = 0;
};

class WeakHandle {
public:
    WeakHandle() = default;
    explicit WeakHandle(Object *object);
    WeakHandle(WeakHandle &&other) noexcept : handle_(std::exchange(other.handle_, 0)) {}
    WeakHandle &operator=(WeakHandle &&other) noexcept;
    WeakHandle(const WeakHandle &) = delete;
    WeakHandle &operator=(const WeakHandle &) = delete;
    ~WeakHandle();

    Object *Get() const;

private:
    uintptr_t handle_ = 0;
};

// ---- Threads --------------------------------------------------------------------------------------------------------

// Threads join the runtime on their first call (Entered); kept for the IL2CPP layer's API. Attaches the calling thread
// to the runtime, as the IL2CPP layer's does (the first call in would anyway). NativeAOT detaches a thread only when it
// ends, so the thread stays attached after the scope: in preemptive mode while it runs the pilot's own code, which
// holds up no collection.
class AttachedThread {
public:
    AttachedThread() { Entered attach; }
};

// The runtime's state as the IL2CPP layer's Runtime() exports report it (its tests ask): the calling thread's runtime
// Thread when it is attached (NativeAOT attaches a thread at its first call in and detaches it only when it ends), and
// the collector's (never incremental here; the heap's size is the memory in use, GC.GetTotalMemory).
struct RuntimeState {
    void *threadCurrent() const;
    bool gcIsIncremental() const { return false; }
    int64_t gcHeapSize() const;
    int64_t gcUsedSize() const;
};
const RuntimeState &Runtime();

// A thread for the game's work, in managed mode for its whole life (above).
template <typename F>
std::thread GameThread(F code) {
    return std::thread([code = std::move(code)]() mutable {
        Entered life;
        code();
    });
}

// A thread in managed mode about to block (a sleep, a lock, a poll, a join) leaves managed mode as the game's own code
// does for a call into native code, a P/Invoke: a transition frame at this point of its stack, with its callee-saved
// registers, so a collection meanwhile goes ahead and scans its stack from here up: every frame of the pilot's. Back in
// managed mode at the end, after any collection under way. Nothing for a thread in native mode.
class Blocking {
public:
    Blocking();
    ~Blocking();
    Blocking(const Blocking &) = delete;
    Blocking &operator=(const Blocking &) = delete;

private:
    alignas(16) uintptr_t frame_[16] = {};
    char *thread_ = nullptr;
};

// Where a collection another thread is waiting for may go ahead, in the pilot's own long work (a search): a load of the
// runtime's flag, and only when a collection waits, a moment in Blocking.
void SafePoint();
// Waits (Blocking in managed mode).
void Sleep(std::chrono::nanoseconds length);
// Whether this thread is in managed mode now (inside Entered, or in a hook the game called).
bool ThreadIsManaged();

// std::lock_guard for a lock that threads in managed mode take: one that has to wait for it waits in Blocking, so a
// holder that waits for a collection cannot hold that collection up for good.
template <typename M>
class LockGuard {
public:
    explicit LockGuard(M &lock) : lock_(lock) {
        if (lock_.try_lock()) return;
        Blocking waiting;
        lock_.lock();
    }
    ~LockGuard() { lock_.unlock(); }
    LockGuard(const LockGuard &) = delete;
    LockGuard &operator=(const LockGuard &) = delete;

private:
    M &lock_;
};

// The runtime suspends threads with a signal too, so blocking calls are retried as on IL2CPP.
template <typename F>
auto RetryOnSignal(F call) {
    while (true) {
        auto result = call();
        if (!(result == -1 && errno == EINTR)) return result;
    }
}

int PollFor(pollfd *waits, nfds_t count, std::chrono::milliseconds timeout);

// ---- Calls ----------------------------------------------------------------------------------------------------------

// Runs code inside the runtime. A std::exception of ours comes back as itself; a game exception aborts the process
// (see the top of this file).
void Invoke(const std::function<void()> &code);

template <typename F>
auto Call(F &&code) -> std::invoke_result_t<F> {
    using R = std::invoke_result_t<F>;
    if constexpr (std::is_void_v<R>) {
        Invoke(std::forward<F>(code));
    } else {
        R result{};
        Invoke([&] { result = code(); });
        return result;
    }
}

// ---- Values ---------------------------------------------------------------------------------------------------------

String *NewString(std::string_view text);
std::string Text(String *text);
ByteArray *NewBytes(const void *data, size_t size);
inline ByteArray *NewBytes(const std::vector<uint8_t> &data) { return NewBytes(data.data(), data.size()); }
std::vector<uint8_t> Bytes(ByteArray *array);
std::string ClassOf(Object *object);
std::string ShortClassOf(Object *object);
std::optional<int> IntFieldOf(Object *object, std::string_view name);
bool IsA(Object *object, const ClassName &type);
std::string EnumName(const ClassName &type, int value);
void SetElement(Array<Object *> *array, size_t index, Object *value);
// A value type's size without the object header.
int32_t ValueSize(const ClassName &type);
// The values of a System.Collections.Generic.SortedList`2, in order.
Refs SortedListValues(Object *sorted);
// The values of a HashSet<int>.
std::vector<int> IntHashSetValues(Object *set);
// A BinaryReader over a copy of bytes, as the game reads a message with.
Object *NewBinaryReader(const std::vector<uint8_t> &bytes);
// The same, giving its MemoryStream too, and the stream's position (how far a reader has read).
Object *NewBinaryReader(const std::vector<uint8_t> &bytes, Object **stream);
int64_t StreamPosition(Object *memoryStream);
// A message's bytes as the game sends them: the type (UInt16) and what package writes to the BinaryWriter it gets.
std::vector<uint8_t> PackWith(uint16_t type, const std::function<void(Object *writer)> &package);
// A new List<int> holding values; a new empty List<element>.
Object *NewIntList(const std::vector<int> &values);
List<Object *> *NewList(const ClassName &element);

// A System.Collections.Generic.Dictionary`2's entries in use, as (key, value); none for null. _entries at 0x10,
// _count at 0x38 (get_Count reads _count - _freeCount at 0x38 and 0x40). The runtime lays an entry {hashCode, next,
// key, value} out as it does any struct holding references: references first, then the other fields largest first
// (alignment), in declared order among equals. A Dictionary<long, LogicPlayerInfo>'s entries read {value, key,
// hashCode, next} in 24 bytes. A struct value aligns as its fields do: a Dictionary<int, ModuleStatus> (seven ints)
// reads {hashCode, next, key, value} in 40. In use when next >= -1. Keys and values here are references or primitives.
namespace dictionary {
struct Field {
    size_t size;
    bool reference;
    size_t align;  // a primitive's own size up to 8; a struct's alignment (a struct of ints: 4)
};
template <typename T>
constexpr size_t AlignOf() {
    if constexpr (std::is_arithmetic_v<T> || std::is_pointer_v<T> || std::is_enum_v<T>)
        return sizeof(T) >= 8 ? 8 : sizeof(T);
    else
        return alignof(T);
}
// The offsets of hashCode, next, key and value, and the entry's size.
template <typename K, typename V>
constexpr std::array<size_t, 5> Layout() {
    std::array<Field, 4> fields{{{4, false, 4},
                                 {4, false, 4},
                                 {sizeof(K), std::is_pointer_v<K>, AlignOf<K>()},
                                 {sizeof(V), std::is_pointer_v<V>, AlignOf<V>()}}};
    bool references = fields[2].reference || fields[3].reference;
    std::array<size_t, 4> order{0, 1, 2, 3};
    if (references) {
        // A stable sort: references, then by size, largest first.
        auto rank = [&](size_t f) { return fields[f].reference ? 1000 : fields[f].size; };
        for (size_t a = 0; a < 4; a++) {
            for (size_t b = a + 1; b < 4; b++) {
                if (rank(order[b]) > rank(order[a])) {
                    size_t moved = order[b];
                    for (size_t c = b; c > a; c--) order[c] = order[c - 1];
                    order[a] = moved;
                }
            }
        }
    }
    std::array<size_t, 5> at{};
    size_t offset = 0, alignment = 1;
    for (size_t f : order) {
        size_t align = fields[f].align;
        offset = (offset + align - 1) / align * align;
        at[f] = offset;
        offset += fields[f].size;
        alignment = align > alignment ? align : alignment;
    }
    at[4] = (offset + alignment - 1) / alignment * alignment;
    return at;
}
}  // namespace dictionary

// ForEachEntry gives each to visit(key, value) as it reads it, keeping nothing; DictionaryEntries keeps them, objects
// as RefTo.
template <typename K, typename V, typename F>
void ForEachEntry(Object *dictionary, F &&visit) {
    static_assert(std::is_trivially_copyable_v<K> && std::is_trivially_copyable_v<V>);
    constexpr auto at = dictionary::Layout<K, V>();
    if (!dictionary) return;
    auto *base = reinterpret_cast<char *>(dictionary);
    auto *entries = *reinterpret_cast<Array<uint8_t> **>(base + 0x10);
    int count = *reinterpret_cast<int32_t *>(base + 0x38);
    if (!entries) return;
    // The array's length counts entries.
    for (int i = 0; i < count && i < (int)entries->capacity; i++) {
        const uint8_t *entry = entries->m_Items + i * at[4];
        int32_t next;
        K key;
        V value;
        std::memcpy(&next, entry + at[1], sizeof next);
        std::memcpy(&key, entry + at[2], sizeof key);
        std::memcpy(&value, entry + at[3], sizeof value);
        if (next >= -1) visit(key, value);
    }
}

template <typename K, typename V>
std::vector<std::pair<Stored<K>, Stored<V>>> DictionaryEntries(Object *dictionary) {
    std::vector<std::pair<Stored<K>, Stored<V>>> found;
    ForEachEntry<K, V>(dictionary, [&](K key, V value) { found.emplace_back(key, value); });
    return found;
}

// ---- Hooks and virtual calls ----------------------------------------------------------------------------------------

void HookAddress(const MethodName &method, void *replacement, void **original);
template <typename R, typename O>
void Hook(const MethodName &method, R replacement, O &original) {
    HookAddress(method, (void *)replacement, (void **)&original);
}

struct VirtualMethod {
    const MethodInfo *method;
    void *code;
};
// The method's override for the object's class: by name on its class and parents, else through the vtable slot the
// declared method has in its own class.
VirtualMethod Virtual(Object *object, const MethodName &method);

// A delegate of the named type (System.Action, or an instantiation the index lists, System.Action`1<System.Int32>)
// that calls `code` as the game calls a closed instance delegate's target: code(target, the delegate's arguments...),
// in managed mode on the invoking thread. The target is a new plain object when none is given.
Object *NewDelegate(const std::string &type, void *code, Object *target = nullptr);
// As the IL2CPP layer's: a delegate of `type` calling `method` (here the code itself, as BNM_CustomMethod gives it in
// the tests' builds).
Object *NewDelegate(const Class &type, const MethodInfo *method);

// One virtual method of a class this program derives (NewDerived): `code` runs in place of the method, called as the
// game calls it (the object first, then the method's parameters), in managed mode on the game's thread.
struct Override {
    const char *method;
    int parameters;
    void *code;
};
// A new object of a class of this program's own, derived from `base`: a copy of base's MethodTable whose parent is
// base and whose vtable slots for the overridden methods hold `code`. The class is made once per base and set of
// overrides and is never freed. Each method's slot is the one base's code for it holds, told apart from other slots
// holding the same code by the game's own classes that override it. Only for calls the game makes through the vtable:
// where the compiler knew every class (LogicCallbacks, ClientLogProvider), it compiled each call as a test of the
// object's class with the overrides inlined, and an object of such a class is never called (the hooks'
// callbacks_aot.cpp).
Object *NewDerived(const ClassName &base, const std::vector<Override> &overrides);

template <typename R, typename... Args>
R DirectVirtual(Object *object, const MethodName &method, Args... args) {
    VirtualMethod resolved = Virtual(object, method);
    Entered inside;
    return ((R (*)(Object *, decltype(Pass(args))..., const MethodInfo *))resolved.code)(object, Pass(args)...,
                                                                                         nullptr);
}
template <typename R, typename... Args>
R CallVirtual(Object *object, const MethodName &method, Args... args) {
    return Call([&] { return DirectVirtual<R>(object, method, args...); });
}

template <typename R, typename... Args>
R Run(const MethodName &method, Object *object, Args... args) {
    return Call([&] { return method.As<R>()[object](args...); });
}
template <typename R, typename... Args>
R RunStatic(const MethodName &method, Args... args) {
    return Call([&] { return method.As<R>()(args...); });
}
// The code of a struct's method that takes the value's own address: the maps give an unboxing stub
// (add x0, x0, #8; b <method>) for a boxed `this`, which this follows.
void *ValueMethodCode(const MethodName &method);

// A method of a struct, which takes the value's address as its `this`.
template <typename R>
R RunOnValue(const MethodName &method, const void *value) {
    return Call([&] { return Method<R>(ValueMethodCode(method))[value](); });
}

}  // namespace hades::game
