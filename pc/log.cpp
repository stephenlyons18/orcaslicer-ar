#include <fcntl.h>
#include <android/log.h>

static const int fd = fcntl(2, F_DUPFD_CLOEXEC, 100);      // before the engine takes the error output for itself
extern "C" int orca_pc_log_fd(void) { return fd < 0 ? 2 : fd; }

// The console's end: at once. The engine's threads still run, and would use what the library's own end has taken away.
#include <jni.h>
#include <unistd.h>
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_engine_Console_quit(JNIEnv*, jclass, jint code) { _exit(code); }
