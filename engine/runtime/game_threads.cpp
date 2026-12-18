// The runtime layer's GC handles, and threads entering and leaving the game's code (game.hpp).
#include "game_internal.hpp"

namespace hades::game {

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

}  // namespace hades::game
