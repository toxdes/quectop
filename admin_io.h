/* Linux-only administration. Never search PATH or inherit caller-controlled
 * service-manager settings when running as root. */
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
#define SYSTEM_DIR "/etc/" PROGRAM_NAME "-managed"
#define USER_DIR PROGRAM_NAME "-managed"
#define DIR_FLAGS (DIRECTORY | NOFOLLOW | CLOEXEC)
#define READ_FLAGS (RDONLY | NONBLOCK | NOFOLLOW | CLOEXEC)

static void say(const char *s) { write_all(1, s, length(s)); }
static void note(const char *s) { write_all(2, s, length(s)); }
static void release_fd(long fd) { call4(N_close, fd, 0, 0, 0); }
static u32 uid(void) { return (u32)call4(N_geteuid, 0, 0, 0, 0); }

struct buffer {
  char *s;
  u32 n, cap;
};
static void push(struct buffer *b, const char *s, unsigned long n) {
  if (n >= b->cap - b->n)
    fail("input too long");
  memcpy(b->s + b->n, s, n);
  b->n += (u32)n;
  b->s[b->n] = 0;
}
static void putstr(struct buffer *b, const char *s) { push(b, s, length(s)); }
#define BUFFER(a)                                                              \
  (struct buffer) { a, 0, sizeof(a) }

struct attrs {
  u32 owner, group, mode, links;
};
static struct attrs attributes(long fd) {
  u8 info[256];
  if (call6(N_statx, fd, (long)"", 0x1000, 31, (long)info, 0) < 0 ||
      (info[0] & 31) != 31)
    fail("cannot verify file ownership");
  return (struct attrs){load_le32(info + 20), load_le32(info + 24),
                        info[28] | (u32)info[29] << 8, load_le32(info + 16)};
}

static long subdir(long dir, const char *name, int create) {
  if (create) {
    long rc = call4(N_mkdir, dir, (long)name, 0700, 0);
    if (rc < 0 && rc != -17)
      fail("cannot create settings directory");
  }
  return openat(dir, name, DIR_FLAGS, 0);
}

static const char *home_dir(char **env) {
  for (; *env; ++env)
    if (prefix(*env, "HOME=/"))
      return *env + 5;
  fail("need an absolute HOME for --user");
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

struct store {
  long dir;
  u32 owner, group;
  int user;
  char path[1024];
};
static int open_store(struct store *st, int user, int create, char **env) {
  st->user = user;
  st->owner = user ? uid() : 0;
  struct buffer path = BUFFER(st->path);
  if (user) {
    if (!st->owner)
      fail("--user requires a non-root account");
    const char *home = home_dir(env);
    putstr(&path, home);
    putstr(&path, "/.config/" USER_DIR);
    long parent = subdir(AT_CWD, home, 0);
    check(parent, "cannot open home directory");
    long config = subdir(parent, ".config", create);
    release_fd(parent);
    if (config == -2 && !create)
      return 0;
    check(config, "cannot open ~/.config");
    st->dir = subdir(config, USER_DIR, create);
    release_fd(config);
  } else {
    putstr(&path, SYSTEM_DIR);
    st->dir = subdir(AT_CWD, SYSTEM_DIR, 0);
  }
  if (st->dir == -2 && !create)
    return 0;
  check(st->dir, "missing managed directory; install the service package");
  struct attrs a = attributes(st->dir);
  if (a.owner != st->owner || (a.mode & (user ? 077 : 022)) ||
      (!user && !service_group(a.group)))
    fail("unsafe managed directory ownership or permissions");
  st->group = a.group;
  return 1;
}

/* A public directory lock would let any local user block revocation. */
static void lock_store(struct store *st) {
  long fd = openat(st->dir, ".lock",
                   RDWR | CREATE | NOFOLLOW | NONBLOCK | CLOEXEC, 0600);
  check(fd, "cannot open administration lock");
  struct attrs a = attributes(fd);
  if (a.owner != st->owner || a.links != 1 || a.mode != 0100600)
    fail("unsafe administration lock");
  check(call4(N_flock, fd, 6, 0, 0),
        "another administration command is running");
  /* Held until this short-lived command exits. */
}

static long stored(struct store *st, const char *name, int secret) {
  long fd = openat(st->dir, name, READ_FLAGS, 0);
  if (fd == -2)
    return -1;
  check(fd, "cannot open managed file");
  struct attrs a = attributes(fd);
  if ((a.mode & 0170000) != 0100000 || a.links != 1 || a.owner != st->owner ||
      (a.mode & (secret ? (st->user ? 077 : 037) : 022)) ||
      (secret && !st->user && a.group != st->group))
    fail("unsafe managed file ownership or permissions");
  return fd;
}
static long try_read_text(long fd, char *s, u32 cap) {
  u32 n = 0;
  for (;;) {
    long r = call4(N_read, fd, (long)(s + n), cap - n, 0);
    if (r == -4)
      continue;
    if (r < 0)
      return -1;
    if (!r)
      break;
    if ((unsigned long)r >= cap - n)
      return -1;
    for (long i = 0; i < r; i++)
      if (!s[n + i])
        return -1;
    n += (u32)r;
  }
  s[n] = 0;
  return n;
}
static u32 read_text(long fd, char *s, u32 cap) {
  long n = try_read_text(fd, s, cap);
  check(n, "unreadable, oversized or invalid settings file");
  return (u32)n;
}
static void save(struct store *st, const char *name, const char *s, u32 n,
                 int secret) {
  long fd = temporary_output_mode(st->dir, ".new", 0600);
  check(fd, "cannot create temporary file");
  if (!st->user)
    check(call4(A_fchown, fd, 0, st->group, 0), "cannot set service group");
  check(call4(A_fchmod, fd,
              st->user ? 0600
              : secret ? 0640
                       : 0644,
              0, 0),
        "cannot set permissions");
  write_all(fd, s, n);
  check(call4(A_fsync, fd, 0, 0, 0), "cannot sync settings");
  check(call4(N_close, fd, 0, 0, 0), "cannot close settings");
  check(call4(N_rename, st->dir, (long)".new", st->dir, (long)name),
        "cannot install settings");
  check(call4(A_fsync, st->dir, 0, 0, 0), "cannot sync settings directory");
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
      struct poll_entry fds[2] = {{(int)fd, POLL_IN, 0},
                                  {(int)interrupt, POLL_IN, 0}};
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
