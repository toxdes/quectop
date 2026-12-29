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
/* Only fixed executable paths, verbs and unit names reach execve. */
#ifndef SYSTEMCTL
#define SYSTEMCTL "/usr/bin/systemctl"
#endif
static enum manager manager_for(int user) {
  if (user)
    return USER;
  if (present("/run/systemd/system", DIRECTORY))
    return SYSTEM;
  if (present("/run/openrc", DIRECTORY))
    return OPENRC;
  return NONE;
}
static int execute(const char *const *args, char **env, int silent) {
  long pid = call6(A_clone, 17, 0, 0, 0, 0, 0); /* fork semantics, SIGCHLD */
  check(pid, "cannot start service manager");
  if (!pid) {
    release_fd(0);
    if (openat(AT_CWD, "/dev/null", RDONLY, 0) != 0)
      finish(127);
    if (silent) {
      release_fd(1);
      release_fd(2);
      if (openat(AT_CWD, "/dev/null", WRONLY, 0) != 1 ||
          openat(AT_CWD, "/dev/null", WRONLY, 0) != 2)
        finish(127);
    }
    call4(A_exec, (long)args[0], (long)args, (long)env, 0);
    finish(127);
  }
  int status;
  long rc;
  u64 deadline = clock_ns(1) + 30000000000ULL;
  for (unsigned i = 0;; ++i) {
    rc = call4(A_wait, pid, (long)&status, 1, 0); /* WNOHANG */
    if (rc && rc != -4)
      break;
    u64 now = clock_ns(1);
    if (!now || now >= deadline || i >= 310)
      fail("service manager timed out; action may still be running");
    sleep_until(now + (i < 5 ? 10000000 : 100000000));
  }
  check(rc, "cannot wait for service manager");
  if (status & 127)
    fail("service manager interrupted");
  return (status >> 8) & 255;
}
static int control(enum manager m, enum action action, char **env) {
  static const char *const verbs[] = {"is-active", "is-enabled",  "enable",
                                      "start",     "stop",        "disable",
                                      "restart",   "try-restart", "prepare"};
  char *clean[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LANG=C", "HOME=/", 0};
  const char *args[7];
  int query = action == ACTIVE || action == ENABLED;
  if (m == NONE)
    fail("no supported service manager; use " PROGRAM_NAME " run");
  if (m == OPENRC) {
    if (action == ENABLED)
      return present("/etc/runlevels/default/" PROGRAM_NAME, PATH_ONLY);
    if (action == ENABLE || action == DISABLE) {
      args[0] = "/sbin/rc-update";
      args[1] = action == ENABLE ? "add" : "del";
      args[2] = PROGRAM_NAME;
      args[3] = "default";
      args[4] = 0;
    } else {
      args[0] = "/sbin/rc-service";
      args[1] = PROGRAM_NAME;
      args[2] = action == ACTIVE            ? "status"
                : action == RESTART_RUNNING ? "restart"
                                            : verbs[action];
      args[3] = 0;
    }
  } else {
    args[0] = SYSTEMCTL;
    args[1] = m == USER ? "--user" : "--system";
    args[2] = "--no-ask-password";
    args[3] = "--no-pager";
    args[4] = verbs[action];
    args[5] = PROGRAM_NAME ".service";
    args[6] = 0;
  }
  int rc = execute(args, m == USER ? env : clean, query);
  if ((action == RESTART || action == START) && rc)
    return 0;
  if (rc == 127 || (!query && rc))
    fail("service manager command failed");
  if (query && rc && m != OPENRC && rc != (action == ACTIVE ? 3 : 1))
    fail("service unavailable; check installation and service manager");
  return !rc;
}
/* Alpine packages leave the account and settings directory to first use. */
#define unprepared(m) ((m) == OPENRC && !present(SYSTEM_DIR, PATH_ONLY | NOFOLLOW))
static void require_manager(enum manager m) {
  if (m == NONE)
    fail("no supported service manager; use " PROGRAM_NAME " run");
  if (m == SYSTEM && present("/etc/systemd/system/" PROGRAM_NAME ".service",
                             PATH_ONLY | NOFOLLOW))
    fail("local unit overrides packaged service; see upgrade guide");
  if (m == SYSTEM &&
      !present("/usr/lib/systemd/system/" PROGRAM_NAME ".service", PATH_ONLY))
    fail("install the packaged systemd unit first");
  if (m == OPENRC && !present("/etc/init.d/" PROGRAM_NAME, PATH_ONLY))
    fail("install the OpenRC service first");
}
#endif
