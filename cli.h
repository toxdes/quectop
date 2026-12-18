/* Managed settings are data, never shell fragments. Values point into argv
 * or the caller's settings buffer for the entire lifetime of run(). */
#include "admin_io.h"
#include "manager.h"

#if HUB_CLI
enum field { DATA, KEY, PROBES, HTTP, CORS, FIELDS };
static const char *const flags[] = {"--data-dir", "--keys", "--probes",
                                    "--http", "--cors"};
#define STATE_DIR "/var/lib/quectop-hub-managed/site"
#else
enum field {
  DATA,
  KEY,
  HUB,
  LIVE,
  INTERVAL,
  PUBLISH,
  POINTS,
  REFRESH,
  DISK,
  THERMAL,
  INTERFACE,
  DRIVE,
  SERVICES,
  FIELDS
};
static const char *const flags[] = {
    "--data-dir",    "--key-file",   "--hub",       "--live-dir",
    "--interval-ms", "--publish-ms", "--points",    "--disk-refresh-ms",
    "--disk",        "--thermal",    "--interface", "--drive",
    "--services"};
#define STATE_DIR "/var/lib/quectop-managed"
#endif
_Static_assert(sizeof(flags) / sizeof(*flags) == FIELDS, "option names");

struct settings {
  const char *v[FIELDS];
};
static void print_pair(const char *label, const char *value) {
  say(label);
  say("  ");
  say(value);
  say("\n");
}
static void option(struct settings *o, const char *flag, const char *value) {
  for (u32 i = 0; i < FIELDS; i++)
    if (equal(flag, flags[i])) {
      if (o->v[i])
        fail("duplicate option");
      if (length(value) > 4095)
        fail("option too long");
      o->v[i] = value;
      return;
    }
  fail("unknown option; see --help");
}
static void check_text(const char *s) {
  if (!*s)
    fail("empty managed option");
  for (; *s; s++)
    if ((u8)*s < 32 || *s == 127)
      fail("control character in option");
}
static void validate(const struct settings *o, int managed) {
  const char *const *v = o->v;
  if (managed) {
    for (int i = 0; i < FIELDS; i++)
      if (v[i])
        check_text(v[i]);
    if (v[DATA] && v[DATA][0] != '/')
      fail("--data-dir needs an absolute path");
  }
#if HUB_CLI
  struct endpoint e;
  if (v[PROBES] && !parse_endpoint(v[PROBES], &e))
    fail("--probes needs IPV4:PORT or [IPV6]:PORT");
  if (v[HTTP] && !equal(v[HTTP], "off") && !parse_endpoint(v[HTTP], &e))
    fail("--http needs IPV4:PORT, [IPV6]:PORT or off");
  if (v[CORS] && (!v[HTTP] || equal(v[HTTP], "off") || !valid_origin(v[CORS])))
    fail("--cors needs --http and one origin, such as https://example.com");
#else
  if (v[INTERVAL])
    interval = option_number(v[INTERVAL], 100, OPTION_MAX_MS);
  if (v[PUBLISH])
    publish = option_number(v[PUBLISH], 100, OPTION_MAX_MS);
  if (v[POINTS])
    points = option_number(v[POINTS], 16, 10000);
  if (v[REFRESH])
    disk_refresh_ms = option_number(v[REFRESH], 1000, 3600000);
  if (v[HUB]) {
    for (const char *c = v[HUB]; *c; c++)
      if (prefix(c, "://"))
        fail("--hub takes HOST:PORT, not a URL");
    if (!parse_hub(v[HUB]) ||
        (managed && !hub_name_bytes && unspecified(&hub_endpoint)))
      fail("--hub needs HOST:PORT, HOST being a name, IPv4 or [IPv6]");
    hub_state = HUB_IDLE;
  }
  if (v[KEY] && !v[HUB])
    fail("--key-file needs --hub");
  if (managed && v[SERVICES]) {
    service_backend = present("/run/systemd/system", DIRECTORY)
                          ? SERVICE_SYSTEMD
                          : SERVICE_OPENRC;
    const char *p = v[SERVICES];
    for (;;) {
      u32 n = service_token(p);
      service_name_size(p, n);
      if (!p[n])
        break;
      p += n + 1;
    }
  }
  if (managed && v[LIVE] && v[LIVE][0] != '/')
    fail("--live-dir needs an absolute path");
#endif
}

#define SETTINGS_BYTES 4096
static long load_config(struct store *st, struct settings *o, char *text) {
  long fd = stored(st, "options", 1);
  if (fd < 0)
    return -1;
  read_text(fd, text, SETTINGS_BYTES);
  while (*text) {
    char *key = text;
    while (*text && *text != ' ' && *text != '\n')
      ++text;
    if (*text != ' ')
      fail("invalid settings");
    *text++ = 0;
    char *value = text;
    while (*text && *text != '\n')
      ++text;
    if (!*text)
      fail("incomplete settings");
    *text++ = 0;
    option(o, key, value);
  }
  if (o->v[KEY])
    fail("invalid managed key path");
#if HUB_CLI
  if (!o->v[DATA] || !o->v[PROBES] || !o->v[HTTP])
#else
  if (!o->v[DATA] || !o->v[HUB])
#endif
    fail("incomplete managed settings");
  return fd;
}
static int changed(const char *a, const char *b) {
  return a && (!b || !equal(a, b));
}

static u32 encode_config(char *out, struct settings *o) {
  struct buffer b = {out, 0, SETTINGS_BYTES};
  for (int i = 0; i < FIELDS; i++)
    if (o->v[i] && i != KEY) {
      putstr(&b, flags[i]);
      putstr(&b, " ");
      putstr(&b, o->v[i]);
      putstr(&b, "\n");
    }
  return b.n;
}

static void run_monitor(const struct settings *o, char **env)
    __attribute__((noreturn));
static void help(void);

static void foreground(int argc, char **argv, char **env) {
  struct settings o = {0};
  for (int i = 0; i < argc; i += 2) {
    if (i + 1 >= argc)
      fail("option requires a value; see --help");
    option(&o, argv[i], argv[i + 1]);
  }
  validate(&o, 0);
  run_monitor(&o, env);
}

static int ready(long fd) { return readiness(fd, 1, 0, 0); }

#include "enroll.h"
#if !HUB_CLI
#include "claim.h"
#endif
#if HUB_CLI
#include "hub/admin.h"
#include "hub/suggest.h"
#endif
static void managed_run(int user, char **env)
    __attribute__((noinline, noreturn));
static void managed_run(int user, char **env) {
  struct store st;
  struct settings o = {0};
  char text[SETTINGS_BYTES];
  if (!uid())
    fail("managed services must run unprivileged");
  check(call4(A_prctl, 4, 0, 0, 0), "cannot disable core dumps");
  if (!open_store(&st, user, 0, env))
    fail("missing settings directory");
  managed_fd = load_config(&st, &o, text);
  check(managed_fd, "not configured");
  readiness(managed_fd, 0, 1, 1);
  managed_group = user ? 0 : st.group;
#if HUB_CLI
  open_registry(&st, 0);
  long key = registry_file(&st);
#else
  long key = stored(&st, ".keys", 1);
#endif
  check(key, "missing managed credentials");
  release_fd(key);
#if HUB_CLI
  load_admin(&st);
  load_viewer();
  settings_dir = st.dir;
#else
  release_fd(st.dir);
#endif
  struct buffer path = BUFFER(st.path);
  path.n = (u32)length(st.path);
#if HUB_CLI
  putstr(&path, "/.devices");
#endif
  putstr(&path, "/.keys");
  o.v[KEY] = st.path;
  validate(&o, 1);
  run_monitor(&o, env);
}

static void administrative(const char *verb, int argc, char **argv, char **env)
    __attribute__((cold, noinline, noreturn));
static void administrative(const char *verb, int argc, char **argv,
                           char **env) {
  int up = equal(verb, "up"), down = equal(verb, "down"),
      status = equal(verb, "status"), set = equal(verb, "set"), user = 0,
      quiet = 0;
  struct settings patch = {0}, o = {0};
  int known = up || down || status || set;
#if HUB_CLI
  int add = equal(verb, "add"), revoke = equal(verb, "revoke");
  const char *name = 0, *address = 0;
  if (add || revoke) {
    if (!argc || !valid_id(argv[0], (u32)length(argv[0])))
      fail("expected a valid device name");
    name = *argv++;
    --argc;
    known = 1;
  }
#else
  int from_stdin = 0;
  char *token_arg = 0;
#endif
  if (!known && *verb == '-')
    fail("put run before foreground options; see --help");
  if (!known)
    fail("unknown command; see --help");
  for (int i = 0; i < argc; i++) {
    const char *arg = argv[i];
    if (equal(arg, "--user"))
      user = 1;
    else if (equal(arg, "--quiet"))
      quiet = 1;
#if HUB_CLI
    else if ((add || up || set) && equal(arg, "--advertise") && i + 1 < argc &&
             !address)
      address = argv[++i];
#else
    else if (up && equal(arg, "--token") && !token_arg && i + 1 < argc)
      token_arg = argv[++i];
    else if (up && equal(arg, "--stdin"))
      from_stdin = 1;
#endif
    else if ((up || set) && i + 1 < argc)
      option(&patch, arg, argv[++i]);
    else
      fail("invalid option or missing value; see --help");
  }
  if (status && quiet)
    fail("--quiet requires a change command");
  if (user && !uid())
    fail("--user requires a non-root account");
  if (!user && uid() && !status)
    fail("system changes require root; use --user for your own service");
  check(call4(A_prctl, 4, 0, 0, 0), "cannot disable core dumps");
  if (!status) {
    call4(A_umask, 077, 0, 0, 0);
  }
  if (!up && patch.v[KEY])
    fail("import credentials only with up");
  enum manager m = manager_for(user);
  struct store st;
  if (up || down || set)
    require_manager(m);
  if (up && m == OPENRC && !present(SYSTEM_DIR, PATH_ONLY | NOFOLLOW))
    control(m, PREPARE, env);
  int found = open_store(&st, user, up, env);
  if (found && !status)
    lock_store(&st);
  if (down) {
    if (m != OPENRC || control(m, ACTIVE, env))
      control(m, STOP, env);
    if (control(m, ENABLED, env))
      control(m, DISABLE, env);
    if (!quiet)
      say("Stopped. Automatic startup disabled.\n");
    finish(0);
  }
  if (status && found && !user && uid()) {
    long fd = openat(st.dir, "options", PATH_ONLY | NOFOLLOW | CLOEXEC, 0);
    if (fd < 0)
      found = 0;
    else {
      print_pair("Service",
                 m != NONE && control(m, ACTIVE, env) ? "running" : "stopped");
      print_pair("Autostart", m == NONE                  ? "unavailable"
                              : control(m, ENABLED, env) ? "enabled"
                                                         : "disabled");
      say("Run status as administrator for details.\n");
      finish(0);
    }
  }
  char text[SETTINGS_BYTES];
  long config = found ? load_config(&st, &o, text) : -1;
  if (config < 0 && !up) {
    if (!status)
      fail("not configured; run up first");
    say("Not configured. Run " PROGRAM_NAME " up to get started.\n");
    finish(0);
  }
  char user_state[1024];
  if (config < 0) {
    if (!user)
      o.v[DATA] = STATE_DIR;
    else {
      struct buffer path = BUFFER(user_state);
      putstr(&path, home_dir(env));
      putstr(&path, "/.local/state/" PROGRAM_NAME "-managed");
#if HUB_CLI
      putstr(&path, "/site");
#endif
      o.v[DATA] = user_state;
    }
#if HUB_CLI
    o.v[PROBES] = "[::]:7070"; /* IPv4 too; IPv4 only without IPv6 */
    o.v[HTTP] = "127.0.0.1:7080";
#endif
  }
#if HUB_CLI
  open_registry(&st, up);
  if (!status)
    check(call4(N_flock, registry_dir, 6, 0, 0), "device registry busy");
  if (up && config >= 0 && registry_file(&st) < 0) {
    long old_key = stored(&st, ".keys", 1);
    check(old_key, "managed keys missing");
    release_fd(old_key);
    check(call4(N_rename, st.dir, (long)".keys", registry_dir, (long)".keys"),
          "cannot migrate managed registry");
  }
#endif
  if (status) {
    validate(&o, 1);
    int active = m != NONE && control(m, ACTIVE, env);
    print_pair("Service", active ? "running" : "stopped");
    print_pair("Autostart", m == NONE                  ? "unavailable"
                            : control(m, ENABLED, env) ? "enabled"
                                                       : "disabled");
#if HUB_CLI
    hub_status(&st, &o, active);
#else
    long key = stored(&st, ".keys", 1);
    check(key, "missing managed credential");
    struct registry r = {0};
    r.n = read_text(key, r.data, sizeof(r.data));
    release_fd(key);
    index_keys(&r);
    crypto_wipe(r.data, sizeof(r.data));
    if (!r.count)
      fail("missing managed credential");
    print_pair("Device", r.devices[0].name);
    print_pair("Connection",
               active && ready(config) ? "connected" : "disconnected");
#endif
    for (int i = 0; i < FIELDS; i++)
      if (o.v[i])
        print_pair(flags[i] + 2, o.v[i]);
    finish(0);
  }
  int active = (up || set) && control(m, ACTIVE, env);
  struct settings old = o;
  int update = config < 0;
#if !HUB_CLI
  int new_directory = changed(patch.v[DATA], o.v[DATA]);
#endif
  for (int i = 0; i < FIELDS; i++)
    if (i != KEY && changed(patch.v[i], o.v[i])) {
#if !HUB_CLI
      if (config >= 0 && (i == INTERVAL || i == POINTS || i == INTERFACE ||
                             i == DRIVE) &&
          !new_directory)
        fail("layout changes require a new --data-dir");
#endif
      o.v[i] = patch.v[i];
      update = 1;
    }
  char out[SETTINGS_BYTES];
#if HUB_CLI
  if (revoke)
    require_manager(m);
  if (patch.v[HTTP] && equal(patch.v[HTTP], "off") && !patch.v[CORS])
    o.v[CORS] = 0;
  validate(&o, 1);
  u32 bytes = encode_config(out, &o);
  char endpoint[264] = {0};
  if (address && !add)
    advertised(endpoint, address, o.v[PROBES]);
  hub_enroll(&st, &o, config < 0, patch.v[KEY], add ? address : 0, name, add,
             quiet);
  if (add)
    finish(0);
  if (revoke) {
    if (m != OPENRC || control(m, ACTIVE, env))
      control(m, RESTART_RUNNING, env);
    if (!quiet)
      say("Device revoked. History retained.\n");
    finish(0);
  }
#else
  char credential[512];
  int enroll = config < 0 || token_arg || from_stdin || patch.v[KEY];
  if (enroll && config >= 0)
    fail("already enrolled; use set --hub to change the endpoint");
  struct registry registry = {0};
  if (enroll)
    probe_enroll(&registry, &o, credential, patch.v[KEY], from_stdin, token_arg);
  validate(&o, 1);
  u32 bytes = encode_config(out, &o);
  if (enroll) {
    long existing = stored(&st, ".keys", 1);
    if (!patch.v[KEY] && prefix(credential, "qt2_"))
      claim_token(&st, &registry);
    if (existing >= 0) {
      /* Interrupted initial setup may have committed the key before options. */
      char saved[sizeof(registry.data)];
      u32 n = read_text(existing, saved, sizeof(saved));
      release_fd(existing);
      if (n != registry.n || !equal(saved, registry.data))
        fail("existing key differs; refusing replacement");
      crypto_wipe(saved, sizeof(saved));
    } else
      save(&st, ".keys", registry.data, registry.n, 1);
    crypto_wipe(&registry, sizeof(registry));
  }
#endif
  int restore = config >= 0 && update;
  if (update) {
    if (config >= 0)
      release_fd(config);
    save(&st, "options", out, bytes, 1);
    config = stored(&st, "options", 1);
    check(config, "cannot open saved settings");
  }
#if !HUB_CLI
  if (enroll)
    call4(N_unlink, st.dir, (long)".claim", 0, 0);
#endif
  int enabling = up && !control(m, ENABLED, env);
  if (enabling)
    control(m, ENABLE, env);
  int started = 1;
  if (active && (update || !readiness(config, 1, 0, 1)))
    started = control(m, RESTART, env);
  else if (up && !active)
    started = control(m, START, env);
  if (up || active) {
    for (int i = 0; started && i < 50 && !ready(config); i++)
      sleep_until(clock_ns(1) + 100000000ULL);
    if (!started || !ready(config)) {
      if (!started || !control(m, ACTIVE, env) || !readiness(config, 1, 0, 1) ||
          HUB_CLI) {
        if (enabling)
          control(m, DISABLE, env);
        if (!active && (m != OPENRC || control(m, ACTIVE, env)))
          control(m, STOP, env);
        if (restore) {
          bytes = encode_config(out, &old);
          save(&st, "options", out, bytes, 1);
          if (active && !control(m, RESTART, env))
            fail("settings restored but restart failed; check logs");
          fail("could not apply settings; previous settings restored");
        }
        fail("service startup failed; check the service logs");
      }
#if !HUB_CLI
      if (!quiet)
        say("Probe running. Hub connection pending; retrying automatically.\n");
      finish(0);
#endif
    }
    if (!quiet) {
#if HUB_CLI
      say("Hub running.\n");
      print_pair("Probes", o.v[PROBES]);
      print_pair("Dashboard", o.v[HTTP]);
#else
      print_pair("Connected to", o.v[HUB]);
#endif
      if (up)
        say(user ? "User service enabled. Boot before login requires "
                   "lingering.\n"
                 : "Automatic startup enabled.\n");
    }
  } else if (!quiet)
    say("Settings saved. Service remains stopped.\n");
#if HUB_CLI
  if (address)
    save(&st, "address", endpoint, (u32)length(endpoint), 0);
#endif
  finish(0);
}

static void cli(long *stack) __attribute__((noreturn));
static void cli(long *stack) {
  int argc = (int)stack[0];
  char **argv = (char **)(stack + 1), **env = argv + argc + 1;
  const char *cmd = argc >= 2 ? argv[1] : "status";
  if (equal(cmd, "--version") || equal(cmd, "-v")) {
    if (argc != 2)
      fail("unexpected version arguments");
    say(PROGRAM_NAME " " QUECTOP_VERSION "\n");
    finish(0);
  }
  const char *arg = argc == 3 ? argv[2] : cmd;
  if (equal(arg, "--help") || equal(arg, "-h")) {
    if (argc == 3 && equal(cmd, "down"))
      say("Usage: " PROGRAM_NAME " down [--user] [--quiet]\n");
    else if (argc == 3 && equal(cmd, "status"))
      say("Usage: " PROGRAM_NAME " status [--user]\n");
#if HUB_CLI
    else if (argc == 3 && equal(cmd, "add"))
      say("Usage: quectop-hub add NAME [--advertise HOST[:PORT]] [--user] "
          "[--quiet]\n");
    else if (argc == 3 && equal(cmd, "revoke"))
      say("Usage: quectop-hub revoke NAME [--user] [--quiet]\n");
#endif
    else
      help();
    finish(0);
  }
  if (equal(cmd, "run")) {
    if (argc == 3 && equal(argv[2], "--managed"))
      managed_run(0, env);
    if (argc == 3 && equal(argv[2], "--managed-user"))
      managed_run(1, env);
    foreground(argc - 2, argv + 2, env);
  }
  for (long i = 0; i < 3; i++)
    (void)attributes(i);
#if HUB_CLI
  if (equal(cmd, "admin"))
    admin_command(argc, argv, env);
#endif
  administrative(cmd, argc >= 2 ? argc - 2 : 0, argc >= 2 ? argv + 2 : argv,
                 env);
}
