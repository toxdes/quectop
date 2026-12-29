/* Service managers. Each platform supplies manager_for, control and
 * require_manager. */
enum manager { NONE, SYSTEM, USER, OPENRC };
enum action {
  ACTIVE,
  ENABLED,
  ENABLE,
  START,
  STOP,
  DISABLE,
  RESTART,
  RESTART_RUNNING,
  PREPARE
};
static int present(const char *path, long flags) {
  long fd = open_file(AT_CWD, path, flags | CLOEXEC, 0);
  if (fd < 0)
    return 0;
  release_fd(fd);
  return 1;
}

#ifdef __APPLE__
#include "darwin/launchd.h"
#elif defined(_WIN32)
#include "windows/service.h"
#else
#include "linux/manager.h"
#endif
