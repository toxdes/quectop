/* quectop-hub: receives probe streams and keeps DATA a static site: the
 * dashboard, hosts.txt and each host's replica files. Any static server can
 * serve DATA; --http adds a built-in one. Single-threaded, nonblocking. */
#include "../platform.h"
#define PROGRAM_NAME "quectop-hub"
#include "../protocol.h"
#include "../.build/assets.h"

static char input[4096]; /* data directory path scratch */

#include "../runtime.h"
#include "../layout.h"
#include "../net.h"
#include "../datadir.h"
#include "../lines.h"
#include "../auth.h"
#include "../noise.h"
#include "hosts.h"
#include "keys.h"
#include "intake.h"
#include "http.h"

extern const u8 asset_style[], asset_style_end[], asset_app[], asset_app_end[],
    asset_index[], asset_index_end[];

/* Writes the embedded dashboard when DATA holds another revision or lacks a
 * file. HTML goes last, then the revision marker. */
static void install_assets(void) {
  static const char revision[] = QUECTOP_ASSETS_REVISION;
  static const struct {
    const char *temporary, *name;
    const u8 *start, *end;
  } assets[] = {{".style.css.tmp", "style.css", asset_style, asset_style_end},
                {".app.js.tmp", "app.js", asset_app, asset_app_end},
                {".index.html.tmp", "index.html", asset_index, asset_index_end}};
  long fd = open_file(data_fd, ".assets.revision", RDONLY | NOFOLLOW, 0);
  long n = fd < 0 ? 0 : os_read(fd, input, sizeof(revision));
  if (fd >= 0)
    close_file(fd);
  int current = n == sizeof(revision) - 1;
  for (u32 i = 0; current && i < sizeof(revision) - 1; ++i)
    current = input[i] == revision[i];
  for (u32 i = 0; current && i < 3; ++i) {
    fd = open_file(data_fd, assets[i].name, RDONLY | NOFOLLOW, 0);
    current = fd >= 0;
    if (fd >= 0)
      close_file(fd);
  }
  if (current)
    return;
  for (u32 i = 0; i < 3; ++i)
    if (!replace_file(data_fd, assets[i].temporary, assets[i].name, assets[i].start,
                      (u32)(assets[i].end - assets[i].start)))
      fail("cannot install dashboard asset");
  if (!replace_file(data_fd, ".assets.revision.tmp", ".assets.revision", revision,
                    sizeof(revision) - 1))
    fail("cannot publish dashboard revision");
}

/* Parses "a.b.c.d:port". */
static int parse_endpoint(const char *s, struct endpoint *e) {
  memset(e, 0, sizeof(*e));
  e->family = 2;
  return parse_ipv4(&s, e->address) && *s++ == ':' && parse_port(s, e);
}
static long listen_on(const char *spec, const char *what, struct endpoint *at) {
  struct endpoint e;
  if (!parse_endpoint(spec, &e))
    fail(what);
  if (at)
    *at = e;
  long fd = open_socket(SOCKET_STREAM);
  check(fd, "cannot create socket");
#ifdef __APPLE__
  struct sockaddr_in address = socket_address(&e);
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  check(bind(fd, (struct sockaddr *)&address, sizeof(address)), "cannot bind address");
  check(listen(fd, 64), "cannot listen");
#else
  int one = 1; /* SOL_SOCKET, SO_REUSEADDR: restart without TIME_WAIT delay */
  call6(N_setsockopt, fd, 1, 2, (long)&one, sizeof(one), 0);
  check(call4(N_bind, fd, (long)&e, sizeof(e), 0), "cannot bind address");
  check(call4(N_listen, fd, 64, 0, 0), "cannot listen");
#endif
  return fd;
}

static void help(void) {
  static const char s[] =
      "quectop-hub " QUECTOP_VERSION ": receives data from quectop probes\n"
      "Usage: quectop-hub [options]\n"
      "       quectop-hub --add-device NAME [--keys FILE]\n"
      "\n"
      "Options:\n"
      "  --probes IPV4:PORT  Address for probe connections\n"
      "                      (default: 127.0.0.1:7070)\n"
      "  --http IPV4:PORT    Serve the data directory over HTTP (default: off)\n"
      "  --cors ORIGIN       Allow ORIGIN, or *, to read --http responses\n"
      "  --keys FILE         Device keys file, required when --probes is not on\n"
      "                      127.0.0.0/8 (default: $HOME/.config/quectop-hub/keys)\n"
      "  --add-device NAME   Add a key for NAME to the keys file, print the key\n"
      "                      line, and exit\n"
      "  --data-dir DIR      Data directory, created if missing\n"
      "                      (default: $HOME/.local/state/quectop-hub)\n"
      "  -v, --version       Print the version and exit\n"
      "  --help              Print this help and exit\n"
      "\n"
      "Connections are encrypted. Device keys authenticate both ends.\n"
      "The data directory is a static website. Serve it with --http or with any\n"
      "static web server.\n";
  write_all(1, s, sizeof(s) - 1);
}

#ifdef __APPLE__
int main(int argc, char **argv, char **env) {
#else
void entry(long *stack) __attribute__((noreturn));
void entry(long *stack) {
  int argc = (int)stack[0];
  char **argv = (char **)(stack + 1);
#endif
  const char *probes_spec = "127.0.0.1:7070", *http_spec = 0, *directory = 0,
             *keys = 0, *new_device = 0;
  for (int i = 1; i < argc; ++i) {
    const char *arg = argv[i];
    if (equal(arg, "--help")) {
      help();
      finish(0);
    }
    if (equal(arg, "--version") || equal(arg, "-v")) {
      static const char version[] = "quectop-hub " QUECTOP_VERSION "\n";
      write_all(1, version, sizeof(version) - 1);
      finish(0);
    }
    if (++i == argc)
      fail("option requires a value; see --help");
    if (equal(arg, "--probes"))
      probes_spec = argv[i];
    else if (equal(arg, "--http"))
      http_spec = argv[i];
    else if (equal(arg, "--cors"))
      cors_origin = argv[i];
    else if (equal(arg, "--keys"))
      keys = argv[i];
    else if (equal(arg, "--add-device"))
      new_device = argv[i];
    else if (equal(arg, "--data-dir"))
      directory = argv[i];
    else
      fail("unknown option; see --help");
  }
  if (cors_origin && (!http_spec || !valid_origin(cors_origin)))
    fail("--cors needs --http and one origin, such as https://example.com");
  set_keys_path(keys, PROGRAM_ENV);
  if (new_device) {
    add_device(new_device);
    finish(0);
  }
  data_fd = prepare_data_directory(&directory, PROGRAM_ENV);
  check(lock_file(data_fd, 1),
        "another quectop-hub owns this data directory");
  install_assets();
#ifdef __APPLE__
  raise_file_limit();
#endif
  load_hosts();
  struct endpoint probes_at;
  long probe_listener = listen_on(probes_spec, "--probes needs IPV4:PORT", &probes_at);
  keys_required = probes_at.address[0] != 127;
  long keys_fd = open_file(AT_CWD, keys_path, RDONLY | NONBLOCK, 0);
  if (keys_fd < 0 && keys_required)
    fail("--probes beyond 127.0.0.1 needs device keys; add one with "
         "--add-device NAME");
  if (keys_fd >= 0 && !private_file(keys_fd))
    fail(PRIVATE_KEYS_FILE);
  if (keys_fd >= 0)
    close_file(keys_fd);
  long http_listener =
      http_spec ? listen_on(http_spec, "--http needs IPV4:PORT", 0) : -1;
  for (u32 i = 0; i < MAX_PROBES; ++i)
    probes[i].fd = -1;
  for (u32 i = 0; i < MAX_CLIENTS; ++i) {
    clients[i].fd = clients[i].file = -1;
    clients[i].buffer = client_buffers[i];
  }

  struct poll_entry entries[2 + MAX_PROBES + MAX_CLIENTS];
  void *owners[2 + MAX_PROBES + MAX_CLIENTS];
  u32 scan_from = 0;
  for (;;) {
    u64 now = clock_ns(1), deadline = now + 3600000000000ULL;
    if (hosts_retry_at && now >= hosts_retry_at)
      publish_hosts();
    u32 count = 2, scan_index = MAX_PROBES;
    entries[0] = (struct poll_entry){(int)probe_listener, POLLIN, 0};
    entries[1] = (struct poll_entry){(int)http_listener, POLLIN, 0}; /* -1: ignored */
    for (u32 i = 0; i < MAX_PROBES; ++i) {
      struct probe *a = &probes[i];
      if (a->fd < 0)
        continue;
      u64 expires = probe_deadline(a);
      if (now >= expires) {
        close_probe(a);
        continue;
      }
      if (expires < deadline)
        deadline = expires;
      if (a->resume_deadline && a->rings == ALL_RINGS &&
          (scan_index == MAX_PROBES || (scan_index < scan_from && i >= scan_from)))
        scan_index = i;
      owners[count] = a;
      entries[count++] = (struct poll_entry){(int)a->fd, POLLIN, 0};
    }
    u32 probes_end = count;
    for (u32 i = 0; i < MAX_CLIENTS; ++i) {
      struct client *c = &clients[i];
      if (c->fd < 0)
        continue;
      if (now >= c->deadline) {
        close_client(c);
        continue;
      }
      if (c->deadline < deadline)
        deadline = c->deadline;
      owners[count] = c;
      entries[count++] =
          (struct poll_entry){(int)c->fd, c->head_bytes ? POLLOUT : POLLIN, 0};
    }
    if (hosts_retry_at && hosts_retry_at < deadline)
      deadline = hosts_retry_at;
    if (scan_index < MAX_PROBES)
      deadline = now; /* Poll ready sockets before the next scan chunk. */
    if (wait_events(entries, count, deadline) <= 0)
      count = 0;
    if (count && entries[0].revents)
      accept_probe(probe_listener);
    if (count && http_listener >= 0 && entries[1].revents)
      accept_client(http_listener);
    for (u32 i = 2; i < count; ++i) {
      short revents = entries[i].revents;
      if (!revents)
        continue;
      if (i < probes_end) {
        struct probe *a = owners[i];
        /* An earlier stream in this pass may have replaced this one. */
        if (a->fd == entries[i].fd)
          read_probe(a);
      } else {
        struct client *c = owners[i];
        if (revents & POLL_FAILED)
          close_client(c);
        else if (c->head_bytes)
          write_client(c);
        else
          read_client(c);
      }
    }
    if (scan_index < MAX_PROBES) {
      struct probe *a = &probes[scan_index];
      scan_from = (scan_index + 1) % MAX_PROBES;
      if (a->fd >= 0 && (clock_ns(1) >= probe_deadline(a) || !resume_probe(a)))
        close_probe(a);
    }
  }
}
