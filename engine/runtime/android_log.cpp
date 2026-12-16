// Android's log, which the game's runtime writes to (an unhandled exception's report among them): to stderr here. The
// program is linked with -rdynamic, so the library's imports of these find them.
#include <cstdarg>
#include <cstdio>

// NOLINTBEGIN(bugprone-reserved-identifier): the names are Android's.
extern "C" {
int __android_log_write(int priority, const char *tag, const char *text) {
    return std::fprintf(stderr, "[game log %d %s] %s\n", priority, tag ? tag : "", text ? text : "");
}
int __android_log_vprint(int priority, const char *tag, const char *format, va_list arguments) {
    std::fprintf(stderr, "[game log %d %s] ", priority, tag ? tag : "");
    int written = std::vfprintf(stderr, format, arguments);
    std::fputc('\n', stderr);
    return written;
}
int __android_log_print(int priority, const char *tag, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = __android_log_vprint(priority, tag, format, arguments);
    va_end(arguments);
    return written;
}
void android_set_abort_message(const char *message) {
    std::fprintf(stderr, "[game abort] %s\n", message ? message : "");
}
}
// NOLINTEND(bugprone-reserved-identifier)
