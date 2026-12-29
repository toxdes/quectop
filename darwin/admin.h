/* macOS side of the management commands. Settings and data share one directory:
 * /etc and /var are symlinks, which the shared path checks reject. */
#include <grp.h>
#include <pwd.h>
#include <readpassphrase.h>
#if HUB_CLI
#include <ifaddrs.h>
#include <net/if.h>
#endif

#if HUB_CLI
#define ACCOUNT "_quectophub"
#define STATE_DIR SYSTEM_DIR "/site"
#define USER_STATE "/.local/state/quectop-hub-managed/site"
#else
#define ACCOUNT "_quectop"
#define STATE_DIR SYSTEM_DIR "/data"
#define USER_STATE "/.local/state/quectop-managed"
#endif
#define ROOT "root"
#define HOME_ROOT "HOME=/"
#define SYSTEM_DIR "/Library/Application Support/" PROGRAM_NAME "-managed"
#define USER_PARENT ".config"
#define USER_DIR PROGRAM_NAME "-managed"
#define USER_NOTE "It starts when you sign in.\n"
#define CLOEXEC O_CLOEXEC
#define uid geteuid
#define disable_dumps() setrlimit(RLIMIT_CORE, &(struct rlimit){0, 0})
#define private_umask() umask(077)
#define set_group(fd, group) fchown((int)(fd), 0, group)
#define set_mode(fd, mode) fchmod((int)(fd), mode)
#define sync_file(fd) fsync((int)(fd))
#define sync_directory sync_file
#define find_file(dir, name) \
  fstatat((int)(dir), name, &(struct stat){0}, AT_SYMLINK_NOFOLLOW)
#define open_root(path) subdir(AT_CWD, "/", 0)
#define run_managed managed_run
#define check_descriptors()     \
  for (long i = 0; i < 3; i++) \
  (void)attributes(i)

static void release_fd(long fd) { close((int)fd); }
static struct attrs attributes(long fd) {
  struct stat info;
  if (fstat((int)fd, &info) < 0)
    fail("cannot verify file ownership");
  return (struct attrs){info.st_uid, info.st_gid, info.st_mode, info.st_nlink};
}
/* A stale directory with a recycled gid must not grant another group access
 * to new device keys. */
static int service_group(u32 gid) {
  struct group *g = getgrnam(ACCOUNT);
  return g && gid && g->gr_gid == gid && (!g->gr_mem || !*g->gr_mem);
}
static long regular_at(long parent, const char *name) {
  long fd = open_file((int)parent, name, READ_FLAGS, 0);
  if (fd >= 0 && regular_file(fd, 0) < 0) {
    release_fd(fd);
    return -22;
  }
  return fd;
}
/* readpassphrase restores the terminal on signals. */
static void read_answer(char *s, u32 cap, const char *prompt, int hidden,
                        int from_stdin) {
  if (hidden && from_stdin && isatty(0))
    fail("redirect --stdin from a pipe or file");
  u32 n = 0;
  if (from_stdin) {
    long r;
    while ((r = os_read(0, s + n, 1)) == -4 || (r > 0 && s[n] != '\n'))
      if (r > 0 && ++n == cap)
        break;
    if (r < 0)
      n = 0;
  } else {
    errno = 0;
    if (!readpassphrase(prompt, s, cap,
                        RPP_REQUIRE_TTY | (hidden ? RPP_ECHO_OFF : RPP_ECHO_ON)))
      fail(errno == ENOTTY
               ? "no controlling terminal; provide noninteractive options"
               : "invalid or oversized input");
    n = (u32)length(s);
  }
  for (u32 i = 0; i < n && i < cap; i++)
    if ((u8)s[i] < 32 || (u8)s[i] >= 127)
      n = 0;
  if (!n || n + 1 >= cap)
    fail("invalid or oversized input");
  s[n] = 0;
}
#if HUB_CLI
static int candidate_ip(const u8 *ip);
static int unique_address(long fd, u8 *address) {
  (void)fd;
  struct ifaddrs *all;
  int found = 0;
  if (getifaddrs(&all))
    return 0;
  for (struct ifaddrs *a = all; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET ||
        !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK))
      continue;
    const u8 *ip = (const u8 *)&((struct sockaddr_in *)a->ifa_addr)->sin_addr;
    if (!candidate_ip(ip))
      continue;
    if (found && load_le32(address) != load_le32(ip)) {
      found = 0;
      break;
    }
    memcpy(address, ip, 4);
    found = 1;
  }
  freeifaddrs(all);
  return found;
}
#endif
