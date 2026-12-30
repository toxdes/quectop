/* Administration. Never search PATH or inherit caller-controlled
 * service-manager settings when running as root. */
#define DIR_FLAGS (RDONLY | DIRECTORY | NOFOLLOW | CLOEXEC)
#define READ_FLAGS (RDONLY | NONBLOCK | NOFOLLOW | CLOEXEC)

static void say(const char *s) { write_all(1, s, length(s)); }
static void note(const char *s) { write_all(2, s, length(s)); }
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
static long subdir(long dir, const char *name, int create);
#ifdef __APPLE__
#include "darwin/admin.h"
#elif defined(_WIN32)
#include "windows/admin.h"
#else
#include "linux/admin.h"
#endif

static long subdir(long dir, const char *name, int create) {
  if (create) {
    long rc = make_directory_mode(dir, name, 0700);
    if (rc < 0 && rc != -17)
      fail("cannot create settings directory");
  }
  return open_file(dir, name, DIR_FLAGS, 0);
}

static const char *home_dir(char **env) {
  for (; *env; ++env)
    if (prefix(*env, HOME_ROOT))
      return *env + 5;
  fail("need an absolute " HOME_NAME " for --user");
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
    putstr(&path, "/" USER_PARENT "/" USER_DIR);
    long parent = subdir(AT_CWD, home, 0);
    check(parent, "cannot open home directory");
    long config = subdir(parent, USER_PARENT, create);
    release_fd(parent);
    if (config == -2 && !create)
      return 0;
    check(config, "cannot open ~/" USER_PARENT);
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
  long fd = open_file(st->dir, ".lock",
                   RDWR | CREATE | NOFOLLOW | NONBLOCK | CLOEXEC, 0600);
  check(fd, "cannot open administration lock");
  struct attrs a = attributes(fd);
  if (a.owner != st->owner || a.links != 1 || a.mode != 0100600)
    fail("unsafe administration lock");
  check(lock_file(fd, 1),
        "another administration command is running");
  /* Held until this short-lived command exits. */
}

static long stored(struct store *st, const char *name, int secret) {
  long fd = open_file(st->dir, name, READ_FLAGS, 0);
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
    long r = os_read(fd, s + n, cap - n);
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
    check(set_group(fd, st->group), "cannot set service group");
  check(set_mode(fd, st->user ? 0600 : secret ? 0640 : 0644),
        "cannot set permissions");
  write_all(fd, s, n);
  check(sync_file(fd), "cannot sync settings");
  check(close_file(fd), "cannot close settings");
  check(rename_file(st->dir, ".new", name),
        "cannot install settings");
  check(sync_directory(st->dir), "cannot sync settings directory");
}
