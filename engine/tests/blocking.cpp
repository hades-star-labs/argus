// The tests' own blocking calls, made where the pilot would use game::Sleep and the like: their thread lives in managed
// mode (main.cpp), and blocked in native code there it would hold every collection up for good (another thread
// collecting while it joins that thread is a deadlock). This executable's pthread_join and nanosleep
// (std::thread::join, std::this_thread::sleep_for) stand in for libc's, which the dynamic linker finds after them, and
// block inside game::Blocking; the tests stay unchanged. The runtime's own calls (from the game's library, as the
// collector's suspension loop sleeps) go straight through.
#include "game.hpp"

#include <dlfcn.h>
#include <pthread.h>
#include <time.h>

namespace {
bool FromTheGame(void *returnAddress) {
    Dl_info info{};
    return dladdr(returnAddress, &info) && (uintptr_t)info.dli_fbase == hades::game::Base();
}
}  // namespace

extern "C" int pthread_join(pthread_t thread, void **result) {
    static auto real = reinterpret_cast<int (*)(pthread_t, void **)>(dlsym(RTLD_NEXT, "pthread_join"));
    if (FromTheGame(__builtin_return_address(0))) return real(thread, result);
    hades::game::Blocking waiting;
    return real(thread, result);
}

extern "C" int nanosleep(const struct timespec *length, struct timespec *left) {
    static auto real =
        reinterpret_cast<int (*)(const struct timespec *, struct timespec *)>(dlsym(RTLD_NEXT, "nanosleep"));
    if (FromTheGame(__builtin_return_address(0))) return real(length, left);
    hades::game::Blocking waiting;
    return real(length, left);
}
