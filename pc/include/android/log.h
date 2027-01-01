// Android's log, for the engine on a PC: a line on the error output as it was when the program started (the engine sends its own
// output here, so writing to stderr would go round in circles).
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

enum { ANDROID_LOG_VERBOSE = 2, ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR, ANDROID_LOG_FATAL };

#ifdef __cplusplus
extern "C" {
#endif
int orca_pc_log_fd(void);          // log.cpp

static inline int __android_log_write(int level, const char* tag, const char* text) {
    return dprintf(orca_pc_log_fd(), "%c %s: %s\n", "??VDIWEF"[level & 7], tag, text);
}
__attribute__((format(printf, 3, 4))) static inline int __android_log_print(int level, const char* tag, const char* format, ...) {
    char text[4096]; va_list a; va_start(a, format); vsnprintf(text, sizeof text, format, a); va_end(a);
    return __android_log_write(level, tag, text);
}
#ifdef __cplusplus
}
#endif
