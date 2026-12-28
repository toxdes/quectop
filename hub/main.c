/* quectop-hub: receives probe streams and keeps DATA a static site: the
 * dashboard, hosts.txt and each host's replica files. Any static server can
 * serve DATA; --http adds a built-in one. Single-threaded, nonblocking. */
#include "../linux.h"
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
#include "../resolve.h"
#include "../noise.h"
#include "hosts.h"
#include "registry.h"
#include "keys.h"
#include "intake.h"
#include "../convert.h"
#include "upgrade.h"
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
  long fd = openat(data_fd, ".assets.revision", RDONLY | NOFOLLOW, 0);
  long n = fd < 0 ? 0 : call4(N_read, fd, (long)input, sizeof(revision), 0);
  if (fd >= 0)
    call4(N_close, fd, 0, 0, 0);
  int current = n == sizeof(revision) - 1;
  for (u32 i = 0; current && i < sizeof(revision) - 1; ++i)
    current = input[i] == revision[i];
  for (u32 i = 0; current && i < 3; ++i) {
    fd = openat(data_fd, assets[i].name, RDONLY | NOFOLLOW, 0);
    current = fd >= 0;
    if (fd >= 0)
      call4(N_close, fd, 0, 0, 0);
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

/* "a.b.c.d:port" or "[IPv6]:port". */
static int parse_endpoint(const char *s, struct endpoint *e) {
  return !parse_address(s, e);
}
static long listen_on(const char *spec, const char *what, struct endpoint *at) {
  struct endpoint e;
  if (!parse_endpoint(spec, &e))
    fail(what);
  long fd = call4(N_socket, e.family, SOCKET_STREAM, 0, 0);
  if (fd == -97 && unspecified(&e)) { /* EAFNOSUPPORT: without IPv6, [::] is 0.0.0.0 */
    e.family = 2;
    fd = call4(N_socket, 2, SOCKET_STREAM, 0, 0);
  }
  check(fd, "cannot create socket");
  if (at)
    *at = e;
  int one = 1, zero = 0; /* SOL_SOCKET, SO_REUSEADDR: restart without TIME_WAIT delay */
  call6(N_setsockopt, fd, 1, 2, (long)&one, sizeof(one), 0);
  if (e.family == IPV6) /* IPPROTO_IPV6, IPV6_V6ONLY off: [::] also takes IPv4 */
    call6(N_setsockopt, fd, 41, 26, (long)&zero, sizeof(zero), 0);
  check(call4(N_bind, fd, (long)&e, endpoint_bytes(&e), 0), "cannot bind address");
  check(call4(N_listen, fd, 64, 0, 0), "cannot listen");
  return fd;
}

static void help(void) {
  static const char s[] =
      "quectop-hub " QUECTOP_VERSION ": receives data from quectop probes\n"
      "Usage: quectop-hub [status|up|down|set|run] [options]\n"
      "       quectop-hub add NAME [--advertise HOST[:PORT]] [--quiet]\n"
      "       quectop-hub admin enable|rotate|disable|private [--user]\n"
      "       quectop-hub revoke NAME\n"
      "  up starts the service at boot and now; down stops and disables it.\n"
      "  set updates saved options. run stays in the foreground.\n"
      "  Use --user for your user service. --advertise sets the shared address.\n"
      "  Managed defaults: probes [::]:7070, HTTP 127.0.0.1:7080.\n"
      "  Managed data: /var/lib/quectop-hub-managed/site. Use --http off to disable.\n"
      "  up --keys /absolute/path imports a registry. add --quiet prints only the 10-minute token.\n"
      "Foreground options and defaults:\n"
      "  --probes IP:PORT    Address for probe connections, IPv6 as [::1]:7070\n"
      "                      (default: 127.0.0.1:7070)\n"
      "  --http IP:PORT      Serve the data directory over HTTP (default: off)\n"
      "  --cors ORIGIN       Allow ORIGIN, or *, to read --http responses\n"
      "  --keys FILE         Device keys file, required outside loopback\n"
      "                      (default: $HOME/.config/quectop-hub/keys)\n"
      "  --data-dir DIR      Data directory, created if missing\n"
      "                      (default: $HOME/.local/state/quectop-hub)\n"
      "  -v, --version       Print the version and exit\n"
      "  --help              Print this help and exit\n"
      "\n"
      "Connections are encrypted. Device keys authenticate both ends.\n"
      "Serving the data directory directly bypasses dashboard sign-in.\n";
  write_all(1, s, sizeof(s) - 1);
}

#define HUB_CLI 1
#include "../cli.h"
#include "devices.h"

void entry(long *stack) { cli(stack); }

static void run_monitor(const struct settings *o, char **env) {
  const char *probes_spec = o->v[PROBES] ? o->v[PROBES] : "127.0.0.1:7070";
  const char *http_spec = o->v[HTTP], *directory = o->v[DATA];
  if (http_spec && equal(http_spec, "off"))
    http_spec = 0;
  cors_origin = o->v[CORS];
  set_keys_path(o->v[KEY], env);
  data_fd = prepare_data_directory(&directory, env);
  check(call4(N_flock, data_fd, 6, 0, 0),
        "another quectop-hub owns this data directory");
  install_assets();
  load_hosts();
  upgrade_hosts();
  struct endpoint probes_at;
  long probe_listener =
      listen_on(probes_spec, "--probes needs IPV4:PORT or [IPV6]:PORT", &probes_at);
  probe_bind = probes_at;
  keys_required = managed_fd >= 0 || !loopback(&probes_at);
  long keys_fd = openat(AT_CWD, keys_path, RDONLY | NONBLOCK | NOFOLLOW, 0);
  if (keys_fd < 0 && keys_required)
    fail("--probes outside loopback needs device keys; use --keys FILE");
  if (keys_fd >= 0 && !(managed_fd >= 0 ? registry_private(keys_fd) : private_file(keys_fd)))
    fail(PRIVATE_KEYS_FILE);
  if (keys_fd >= 0)
    call4(N_close, keys_fd, 0, 0, 0);
  long http_listener =
      http_spec ? listen_on(http_spec, "--http needs IPV4:PORT, [IPV6]:PORT or off", 0) : -1;
  for (u32 i = 0; i < MAX_PROBES; ++i)
    probes[i].fd = -1;
  for (u32 i = 0; i < MAX_CLIENTS; ++i) {
    clients[i].fd = clients[i].file = -1;
    clients[i].buffer = client_buffers[i];
  }

  struct poll_entry entries[2 + MAX_PROBES + MAX_CLIENTS];
  void *owners[2 + MAX_PROBES + MAX_CLIENTS];
  mark_ready(1);
  u32 scan_from = 0;
  for (;;) {
    u64 now = clock_ns(1), deadline = now + 3600000000000ULL;
    if (hosts_retry_at && now >= hosts_retry_at)
      publish_hosts();
    u32 count = 2, scan_index = MAX_PROBES;
    entries[0] = (struct poll_entry){(int)probe_listener, POLL_IN, 0};
    entries[1] = (struct poll_entry){(int)http_listener, POLL_IN, 0}; /* -1: ignored */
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
      entries[count++] = (struct poll_entry){(int)a->fd, POLL_IN, 0};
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
          (struct poll_entry){(int)c->fd, c->head_bytes ? POLL_OUT : POLL_IN, 0};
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
        /* An earlier stream or a new connection may have replaced this one. */
        if (a->fd == entries[i].fd)
          read_probe(a);
      } else {
        struct client *c = owners[i];
        if (c->fd != entries[i].fd)
          continue; /* a new client took the slot in this pass */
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
