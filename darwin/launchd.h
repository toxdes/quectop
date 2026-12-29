/* launchd jobs. An installed property list means automatic startup, and a
 * loaded job means running. Only fixed executable paths are started. */
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>
#ifndef LAUNCHCTL
#define LAUNCHCTL "/bin/launchctl"
#endif
#define LABEL "com.toxdes." PROGRAM_NAME
#define unprepared(m) ((m) == SYSTEM) /* every step repeats safely */
#define require_manager(m) ((void)(m))

static enum manager manager_for(int user) { return user ? USER : SYSTEM; }
static int execute(const char *const *args, char **env) {
  posix_spawn_file_actions_t actions;
  pid_t pid;
  int status;
  if (posix_spawn_file_actions_init(&actions))
    fail("cannot start service manager");
  for (int i = 0; i < 3; i++)
    posix_spawn_file_actions_addopen(&actions, i, "/dev/null", O_RDWR, 0);
  if (posix_spawn(&pid, args[0], &actions, NULL, (char *const *)args, env))
    fail("cannot start service manager");
  posix_spawn_file_actions_destroy(&actions);
  for (u32 i = 0;; i++) {
    pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == pid)
      break;
    if (done < 0 && errno != EINTR)
      fail("cannot wait for service manager");
    if (i >= 310)
      fail("service manager timed out; action may still be running");
    sleep_until(clock_ns(1) + (i < 5 ? 10000000 : 100000000));
  }
  if (!WIFEXITED(status))
    fail("service manager interrupted");
  return WEXITSTATUS(status);
}

/* macOS updates claim IDs from 300 up, and Nix uses 350 to 382. */
static u32 free_id(void) {
  for (u32 id = 399; id > 350; id--)
    if (!getpwuid(id) && !getgrgid(id))
      return id;
  fail("no free ID for the " ACCOUNT " account");
}
static void directory_entry(const char *path, const char *key, const char *value,
                            char **env) {
  const char *const args[] = {"/usr/bin/dscl", ".", "-create", path, key, value, 0};
  if (execute(args, env))
    fail("cannot create the " ACCOUNT " account");
}
static void owned_directory(const char *path, u32 owner, u32 group, int mode) {
  long rc = make_directory_mode(AT_CWD, path, 0700);
  long fd = rc < 0 && rc != -EEXIST ? rc : open_file(AT_CWD, path, DIR_FLAGS, 0);
  check(fd, "cannot create managed directory");
  check(fchown((int)fd, owner, group), "cannot set directory owner");
  check(fchmod((int)fd, (mode_t)mode), "cannot set permissions");
  release_fd(fd);
}
/* Homebrew's stable symlink stays as it is, so upgrades keep the job valid. */
static void program_path(char path[1024]) {
  u32 bytes = 1024;
  if (_NSGetExecutablePath(path, &bytes) || *path != '/')
    fail("start " PROGRAM_NAME " by its absolute path");
}
/* What a Linux package installs: the service account and its directories. */
static void prepare_system(char **env) {
  char path[1024];
  program_path(path);
  if (prefix(path, "/Users/"))
    fail("move " PROGRAM_NAME " to /usr/local/bin; services cannot read home directories");
  struct group *g = getgrnam(ACCOUNT);
  char text[11];
  u32 group = g ? g->gr_gid : free_id();
  *decimal(text, group) = 0;
  if (!g)
    directory_entry("/Groups/" ACCOUNT, "PrimaryGroupID", text, env);
  struct passwd *p = getpwnam(ACCOUNT);
  if (!p || p->pw_gid != group) {
    /* The group comes last and marks a complete account. */
    char id[11];
    *decimal(id, p ? p->pw_uid : getpwuid(group) ? free_id() : group) = 0;
    const char *const entries[][2] = {
        {"UniqueID", id},         {"RealName", PROGRAM_NAME},
        {"IsHidden", "1"},        {"UserShell", "/usr/bin/false"},
        {"Password", "*"},        {"NFSHomeDirectory", "/var/empty"},
        {"PrimaryGroupID", text}};
    for (u32 i = 0; i < sizeof(entries) / sizeof(*entries); i++)
      directory_entry("/Users/" ACCOUNT, entries[i][0], entries[i][1], env);
    for (u32 i = 0; i < 50; i++) { /* lookups are cached briefly */
      p = getpwnam(ACCOUNT);
      if (p && p->pw_gid == group && service_group(group))
        break;
      sleep_until(clock_ns(1) + 100000000);
    }
  }
  if (!p || !p->pw_uid || p->pw_gid != group)
    fail("the " ACCOUNT " account is unusable");
  owned_directory(SYSTEM_DIR, 0, group, 0755);
  owned_directory(STATE_DIR, p->pw_uid, group, 0700);
}

static void put_xml(struct buffer *b, const char *s) {
  for (; *s; s++)
    if (*s == '&')
      putstr(b, "&amp;");
    else if (*s == '<')
      putstr(b, "&lt;");
    else
      push(b, s, 1);
}
/* Opens a file's directory, which a new user account may still lack. */
static long parent_directory(char *path, const char **name) {
  char *end = path + length(path);
  while (end[-1] != '/')
    --end;
  end[-1] = 0;
  make_directory_mode(AT_CWD, path, 0700);
  long dir = open_file(AT_CWD, path, RDONLY | DIRECTORY, 0);
  end[-1] = '/';
  *name = end;
  check(dir, "cannot open a directory in Library");
  return dir;
}
static void write_job(int user, char *plist, const char *home) {
  char path[1024], log[1100], text[8192];
  struct buffer l = BUFFER(log), b = BUFFER(text);
  putstr(&l, home);
  putstr(&l, "/Library/Logs/" PROGRAM_NAME ".log");
  program_path(path);
  putstr(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>\n"
             "<key>Label</key><string>" LABEL "</string>\n"
             "<key>ProgramArguments</key><array><string>");
  put_xml(&b, path);
  putstr(&b, user ? "</string><string>run</string><string>--managed-user</string></array>\n"
                  : "</string><string>run</string><string>--managed</string></array>\n"
                    "<key>UserName</key><string>" ACCOUNT "</string>\n"
                    "<key>GroupName</key><string>" ACCOUNT "</string>\n");
  putstr(&b, "<key>RunAtLoad</key><true/>\n"
             "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
             "<key>ThrottleInterval</key><integer>5</integer>\n"
             "<key>Umask</key><integer>63</integer>\n"
             "<key>StandardErrorPath</key><string>");
  put_xml(&b, log);
  putstr(&b, "</string>\n</dict></plist>\n");

  const char *name;
  long dir = parent_directory(log, &name);
  long fd = open_file(dir, name, WRONLY | CREATE | APPEND | NOFOLLOW | NONBLOCK, 0600);
  check(fd, "cannot create the log in Library/Logs");
  u32 links; /* administrators may link other files there */
  if (regular_file(fd, &links) < 0 || links != 1)
    fail("unsafe log file in Library/Logs");
  struct passwd *p = user ? 0 : getpwnam(ACCOUNT);
  if (!user && (!p || fchown((int)fd, p->pw_uid, p->pw_gid)))
    fail("cannot set the log's owner");
  release_fd(fd);
  release_fd(dir);

  dir = parent_directory(plist, &name);
  fd = temporary_output_mode(dir, "." LABEL ".new", 0644);
  check(fd, "cannot create the launchd job");
  check(set_mode(fd, 0644), "cannot set permissions");
  write_all(fd, text, b.n);
  if (sync_file(fd) || close_file((int)fd) ||
      rename_file((int)dir, "." LABEL ".new", name))
    fail("cannot install the launchd job");
  release_fd(dir);
}

static int control(enum manager m, enum action action, char **env) {
  char *clean[] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin", "LANG=C", "HOME=/", 0};
  char id[16], plist[1100], target[128];
  const char *domain = "system", *home = "";
  struct buffer job = BUFFER(target), path = BUFFER(plist);
  if (m == USER) {
    memcpy(id, "gui/", 4);
    *decimal(id + 4, uid()) = 0;
    domain = id;
    home = home_dir(env);
    putstr(&path, home);
  } else
    env = clean;
  putstr(&path, m == USER ? "/Library/LaunchAgents/" LABEL ".plist"
                          : "/Library/LaunchDaemons/" LABEL ".plist");
  putstr(&job, domain);
  putstr(&job, "/" LABEL);
  const char *const show[] = {LAUNCHCTL, "print", target, 0},
                    *const load[] = {LAUNCHCTL, "bootstrap", domain, plist, 0},
                    *const unload[] = {LAUNCHCTL, "bootout", target, 0};
  switch (action) {
  case PREPARE:
    prepare_system(env);
    return 1;
  case ENABLED:
    return present(plist, RDONLY);
  case ENABLE:
    write_job(m == USER, plist, home);
    return 1;
  case DISABLE:
    check(remove_file(AT_CWD, plist), "cannot remove the launchd job");
    return 1;
  case ACTIVE:
    return !execute(show, env);
  case START:
    return !execute(load, env);
  default:
    break;
  }
  if (action == RESTART_RUNNING && execute(show, env))
    return 1;
  execute(unload, env); /* reports an error while the job still exits */
  for (u32 i = 0; !execute(show, env); i++) {
    if (i == 300)
      fail("service did not stop");
    sleep_until(clock_ns(1) + 100000000);
  }
  return action == STOP || !execute(load, env);
}
