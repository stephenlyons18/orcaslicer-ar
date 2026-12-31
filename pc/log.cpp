#include <fcntl.h>
#include <android/log.h>

static const int fd = fcntl(2, F_DUPFD_CLOEXEC, 100);      // before the engine takes the error output for itself
extern "C" int orca_pc_log_fd(void) { return fd < 0 ? 2 : fd; }
