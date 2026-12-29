/* Linux side of the management commands: raw system calls, the packaged
 * service accounts and the terminal. */
#if defined(__x86_64__)
enum {
  A_clone = 56,
  A_exec = 59,
  A_wait = 61,
  A_ioctl = 16,
  A_fsync = 74,
  A_fchown = 93,
  A_fchmod = 91,
  A_mask = 14,
  A_prctl = 157,
  A_signal_fd = 289,
  A_umask = 95
};
#elif defined(__aarch64__)
enum {
  A_clone = 220,
  A_exec = 221,
  A_wait = 260,
  A_ioctl = 29,
  A_fsync = 82,
  A_fchown = 55,
  A_fchmod = 52,
  A_mask = 135,
  A_prctl = 167,
  A_signal_fd = 74,
  A_umask = 166
};
#else
enum {
  A_clone = 120,
  A_exec = 11,
  A_wait = 114,
  A_ioctl = 54,
  A_fsync = 118,
  A_fchown = 207,
  A_fchmod = 94,
  A_mask = 175,
  A_prctl = 172,
  A_signal_fd = 355,
  A_umask = 60
};
#endif
#define CLOEXEC 0x80000
#define ROOT "root"
#define HOME_ROOT "HOME=/"
#define SYSTEM_DIR "/etc/" PROGRAM_NAME "-managed"
#if HUB_CLI
#define STATE_DIR "/var/lib/quectop-hub-managed/site"
#define USER_STATE "/.local/state/quectop-hub-managed/site"
#else
#define STATE_DIR "/var/lib/quectop-managed"
#define USER_STATE "/.local/state/quectop-managed"
#endif
#define USER_PARENT ".config"
#define USER_DIR PROGRAM_NAME "-managed"
#define USER_NOTE "Boot before login requires lingering.\n"
#define disable_dumps() call4(A_prctl, 4, 0, 0, 0)
#define private_umask() call4(A_umask, 077, 0, 0, 0)
#define find_file(dir, name) openat(dir, name, PATH_ONLY | NOFOLLOW | CLOEXEC, 0)
#define set_group(fd, group) call4(A_fchown, fd, 0, group, 0)
#define set_mode(fd, mode) call4(A_fchmod, fd, mode, 0, 0)
#define sync_file(fd) call4(A_fsync, fd, 0, 0, 0)
#define sync_directory sync_file
#define open_root(path) subdir(AT_CWD, "/", 0)
#define run_managed managed_run
#define check_descriptors()     \
  for (long i = 0; i < 3; i++) \
  (void)attributes(i)

static void release_fd(long fd) { call4(N_close, fd, 0, 0, 0); }
static u32 uid(void) { return (u32)call4(N_geteuid, 0, 0, 0, 0); }

static struct attrs attributes(long fd) {
  u8 info[256];
  if (call6(N_statx, fd, (long)"", 0x1000, 31, (long)info, 0) < 0 ||
      (info[0] & 31) != 31)
    fail("cannot verify file ownership");
  return (struct attrs){load_le32(info + 20), load_le32(info + 24),
                        info[28] | (u32)info[29] << 8, load_le32(info + 16)};
}

/* The package creates the system directory root:service, mode 0755.
 * Only its group can read the root-owned credential file. */
/* Resolve only the local, package-created group. A stale directory with a
 * recycled gid must not grant another group access to new device keys. */
static int service_group(u32 gid) {
#if HUB_CLI
  static const char name[] = "quectop-hub:";
#else
  static const char name[] = "quectop-probe:";
#endif
  struct lines groups = open_lines("/etc/group");
  check(groups.fd, "cannot open /etc/group");
  const char *line;
  u32 n;
  int valid = 0;
  while (next_line(&groups, &line, &n)) {
    if (n < sizeof(name) || !prefix(line, name))
      continue;
    u32 i = sizeof(name) - 1;
    while (i < n && line[i] != ':')
      ++i;
    u32 start = ++i;
    u64 id = 0;
    while (i < n && line[i] >= '0' && line[i] <= '9' && i - start < 10)
      id = id * 10 + (u32)(line[i++] - '0');
    if (i > start && i < n && line[i] == ':' && gid && id == gid) {
      /* Alpine lists the primary account explicitly. */
      ++i;
      valid = i == n;
      if (n - i == sizeof(name) - 2) {
        valid = 1;
        for (u32 j = 0; j < n - i; j++)
          if (line[i + j] != name[j])
            valid = 0;
      }
    }
    break;
  }
  close_lines(&groups);
  return valid;
}

static void read_answer(char *s, u32 cap, const char *prompt, int hidden,
                        int from_stdin) {
  long fd = from_stdin ? 0 : openat(AT_CWD, "/dev/tty", RDWR | CLOEXEC, 0);
  check(fd, "no controlling terminal; provide noninteractive options");
  u32 attrs[9], saved = 0;
  u64 block = 0x84007, old = 0; /* HUP, INT, QUIT, TERM, TSTP */
  long interrupt = -1;
  if (hidden && from_stdin && call4(A_ioctl, fd, 0x5401, (long)attrs, 0) == 0)
    fail("redirect --stdin from a pipe or file");

  if (hidden && !from_stdin) {
    check(call4(A_mask, 0, (long)&block, (long)&old, 8),
          "cannot block signals");
    interrupt = call4(A_signal_fd, -1, (long)&block, 8, CLOEXEC);
    check(interrupt, "cannot watch terminal signals");
    check(call4(A_ioctl, fd, 0x5401, (long)attrs, 0),
          "cannot read terminal mode");
    saved = attrs[3];
    attrs[3] &= ~(8u | 64u); /* ECHO, ECHONL */
    check(call4(A_ioctl, fd, 0x5402, (long)attrs, 0),
          "cannot hide terminal input");
  }
  u32 n = 0;
  int bad = !from_stdin && !try_write_all(fd, prompt, length(prompt));
  while (!bad) {
    if (interrupt >= 0) {
      struct poll_entry fds[2] = {{(int)fd, POLLIN, 0},
                                  {(int)interrupt, POLLIN, 0}};
      if (call6(N_ppoll, (long)fds, 2, 0, 0, 8, 0) <= 0 || fds[1].revents) {
        bad = 1;
        break;
      }
    }
    char c;
    long r = call4(N_read, fd, (long)&c, 1, 0);
    if (r == -4)
      continue;
    if (r < 0)
      bad = 1;
    if (r <= 0 || c == '\n')
      break;
    if ((u8)c < 32 || (u8)c >= 127 || n + 1 >= cap)
      bad = 1;

    if (!bad)
      s[n++] = c;
  }
  if (hidden && !from_stdin) {
    release_fd(interrupt);
    attrs[3] = saved;
    check(call4(A_ioctl, fd, bad ? 0x5404 : 0x5402, (long)attrs, 0),
          "cannot restore terminal mode");
    check(call4(A_mask, 2, (long)&old, 0, 8), "cannot restore signals");
    note("\n");
  }
  if (!from_stdin)
    release_fd(fd);
  if (bad || !n)
    fail("invalid or oversized input");
  s[n] = 0;
}
/* Pin the inode before opening for I/O. Even a substituted device node
 * must not get opened by the privileged reader. */
static long regular_at(long parent, const char *name) {
  long pin = openat(parent, name, PATH_ONLY | CLOEXEC | NOFOLLOW, 0);
  if (pin < 0)
    return pin;
  if (regular_file(pin, 0) < 0) {
    release_fd(pin);
    return -22;
  }
  static const char base[] = "/proc/self/fd/";
  char path[sizeof(base) + 10], *p = path + sizeof(path) - 1;
  *p = 0;
  u32 value = (u32)pin;
  do {
    *--p = (char)('0' + value % 10);
    value /= 10;
  } while (value);
  p -= sizeof(base) - 1;
  memcpy(p, base, sizeof(base) - 1);
  long fd = openat(AT_CWD, p, RDONLY | CLOEXEC | NONBLOCK, 0);
  release_fd(pin);
  return fd;
}
#if HUB_CLI
/* SIOCGIFCONF returns one ifreq per IPv4 address. A truncated list cannot
 * establish uniqueness. */
static int candidate_ip(const u8 *ip);
static int unique_address(long fd, u8 *address) {
  struct iface {
    char name[16];
    union {
      u8 addr[16]; /* sockaddr_in */
      u16 flags;
      long padding[sizeof(long) == 8 ? 3 : 4];
    } value;
  } rows[32];
  struct {
    int bytes;
    struct iface *rows;
  } list = {sizeof(rows), rows};
  if (call4(A_ioctl, fd, 0x8912, (long)&list, 0) < 0 ||
      (u32)list.bytes >= sizeof(rows))
    return 0;
  int found = 0;
  for (u32 i = 0; i < list.bytes / sizeof(*rows); i++) {
    struct iface flags = rows[i];
    const u8 *ip = rows[i].value.addr + 4;
    if (!candidate_ip(ip))
      continue;
    if (call4(A_ioctl, fd, 0x8913, (long)&flags, 0) < 0)
      return 0;
    if (!(flags.value.flags & 1) || (flags.value.flags & 8))
      continue;
    if (found && load_le32(address) != load_le32(ip))
      return 0;
    memcpy(address, ip, 4);
    found = 1;
  }
  return found;
}
#endif
