#include "platform.h"
#define PROGRAM_NAME "quectop"
#define TEMP_BIAS 2048
#include "protocol.h"

static u32 interval = 5000, publish = 30000, points = 1000;
static long directory_fd, live_directory_fd;
/* uplink.h hooks, called while persisting. */
static void uplink_record(u32 tier, const unsigned char *record);
static void uplink_live(u32 bytes);
static void uplink_disks(void);

#include "runtime.h"
#include "layout.h"
#include "net.h"
#ifndef __linux__
static ALIGNED_INPUT char input[4096];
#else
#include "proc.h"
#endif
#include "metrics.h"
#include "disks.h"
#include "services.h"
#include "sampling.h"
#include "history.h"
#include "lines.h"
#include "auth.h"
#include "resolve.h"
#include "noise.h"
#include "uplink.h"
#include "convert.h"
#include "topology.h"
#include "datadir.h"
#include "startup.h"

#define HUB_CLI 0
#include "cli.h"

#ifdef __linux__
static long *process_stack;
void entry(long *stack) {
  process_stack = stack;
  /* The auxiliary vector follows argv and envp; AT_PAGESZ is 6. */
  long *p = stack + stack[0] + 2;
  while (*p)
    ++p;
  for (++p; *p; p += 2)
    if (*p == 6)
      page_bytes = (u64)p[1];
  cli(stack);
}
#elif defined(_WIN32)
#include "windows/start.h"
#else
int main(int argc, char **argv, char **env) { cli(argc, argv, env); }
#endif

/* Converts v1 history, then history written for another device layout. */
static void convert_existing_history(void) {
  const struct target want = {
      {core_count, frequency_count, frequency_bits, interface_count, drive_count},
      points, interval, id_bits, metadata_bytes, id_wire};
  int converted;
#ifdef __linux__ /* v1 never shipped elsewhere */
  converted = convert_history(directory_fd, &want);
  if (converted == -1)
    fail("cannot convert v1 history; check free space");
  static const char done[] = PROGRAM_NAME ": converted v1 history\n",
                    other[] = PROGRAM_NAME ": v1 history has other settings; "
                                           "starting new history\n";
  if (converted > 0)
    write_all(2, done, sizeof(done) - 1);
  else if (converted == -2)
    write_all(2, other, sizeof(other) - 1);
#endif
  static const char moved[] = PROGRAM_NAME ": devices changed; converted "
                                           "history, old files in archive/\n";
  converted = relayout_history(directory_fd, &want);
  if (converted == -1)
    fail("cannot convert history to the new device layout; check free space");
  if (converted > 0)
    write_all(2, moved, sizeof(moved) - 1);
}

#ifdef __linux__
/* A CPU came online: write buffered history and start over, so startup
 * converts history to the new layout. */
static void restart_for_new_cpu(void) {
  flush_pending();
  static const char message[] = PROGRAM_NAME ": CPU added; restarting\n";
  write_all(2, message, sizeof(message) - 1);
  for (long fd = 3; fd < 1024; ++fd)
    call4(N_close, fd, 0, 0, 0);
  char **argv = (char **)(process_stack + 1);
  call4(N_execve, (long)"/proc/self/exe", (long)argv,
        (long)(argv + process_stack[0] + 1), 0);
  fail("cannot restart after a CPU was added");
}

/* The first CPU thermal zone, else a CPU hwmon chip, else thermal_zone0. */
static const char *default_thermal(void) {
  static const char *const zone = "/sys/class/thermal/thermal_zone",
                           *const chip = "/sys/class/hwmon/hwmon";
  static char path[64];
  char text[16];
  for (u32 pass = 0; pass < 2; ++pass)
    for (u32 i = 0; i < 32; ++i) {
      unsigned long base = length(pass ? chip : zone);
      memcpy(path, pass ? chip : zone, base);
      char *end = decimal(path + base, i);
      memcpy(end, pass ? "/name" : "/type", 6);
      long fd = openat(AT_CWD, path, RDONLY, 0), n = 0;
      if (fd >= 0) {
        n = call4(N_read, fd, (long)text, sizeof(text) - 1, 0);
        call4(N_close, fd, 0, 0, 0);
      }
      if (n <= 0)
        continue;
      text[n] = 0;
      if (text[n - 1] == '\n')
        text[n - 1] = 0;
      int cpu = 0;
      for (const char *p = text; !pass && *p; ++p)
        cpu |= prefix(p, "cpu");
      if (!pass && (cpu || equal(text, "x86_pkg_temp"))) {
        memcpy(end, "/temp", 6);
        return path;
      }
      if (pass && (equal(text, "coretemp") || equal(text, "k10temp") ||
                   equal(text, "zenpower") || equal(text, "cpu_thermal"))) {
        /* k10temp offsets Tctl on some Ryzens; Tdie is the die itself. */
        memcpy(end, "/temp2_label", 13);
        fd = openat(AT_CWD, path, RDONLY, 0);
        n = fd >= 0 ? call4(N_read, fd, (long)text, 5, 0) : 0;
        if (fd >= 0)
          call4(N_close, fd, 0, 0, 0);
        memcpy(end, n == 5 && prefix(text, "Tdie") ? "/temp2_input"
                                                    : "/temp1_input",
               13);
        return path;
      }
    }
  return "/sys/class/thermal/thermal_zone0/temp";
}
#endif

static void run_monitor(const struct settings *o, char **env) {
  const char *directory = o->v[DATA], *live_directory = o->v[LIVE];
#ifdef __linux__
  const char *thermal = o->v[THERMAL] ? o->v[THERMAL] : default_thermal();
#endif
  interface = o->v[INTERFACE];
  drive_option = o->v[DRIVE];
  services_option = o->v[SERVICES];
  disk_path = o->v[DISK];
  key_file = o->v[KEY];
  if (hub_state && !key_file && !hub_name_bytes &&
      !loopback(&hub_endpoint))
    fail("--hub outside loopback needs --key-file");
  measure_services(env);
#if defined(__arm__)
  if (!clock_ns(1))
    fail("ARM32 requires Linux 5.1+ with time64 syscalls enabled");
#endif
  directory_fd = prepare_data_directory(&directory, env);
  check(lock_file(directory_fd, 1),
        "another quectop owns this data directory");
  live_directory_fd = directory_fd;
  if (live_directory && !equal(live_directory, directory)) {
    live_directory_fd = open_file(AT_CWD, live_directory, RDONLY | DIRECTORY, 0);
    check(live_directory_fd, "cannot open live directory");
    check(lock_file(live_directory_fd, 1),
          "another quectop owns this live directory");
  }
#ifdef __linux__
  cpu_fd = open_file(AT_CWD, "/proc/stat", RDONLY, 0);
  check(cpu_fd, "cannot open /proc/stat");
  net_fd = open_file(AT_CWD, "/proc/net/dev", RDONLY, 0);
  check(net_fd, "cannot open /proc/net/dev");
  diskstats_fd = open_file(AT_CWD, "/proc/diskstats", RDONLY, 0);
  if (drive_option && diskstats_fd < 0)
    fail("--drive needs /proc/diskstats");
  mounts_fd = open_file(AT_CWD, "/proc/self/mounts", RDONLY, 0);
  check(mounts_fd, "cannot open mount list");
#endif
  read_host_name();
  initialize_topology();
  initialize_services();
  if (hub_state)
    check_uplink_layout();
  convert_existing_history();
  open_history();
#ifdef __linux__
  mem_fd = open_file(AT_CWD, "/proc/meminfo", RDONLY, 0);
  vmstat_fd = open_file(AT_CWD, "/proc/vmstat", RDONLY, 0);
  temp_fd = open_file(AT_CWD, thermal, RDONLY, 0);
  static const char *const pressure_paths[3] = {
      "/proc/pressure/cpu", "/proc/pressure/memory", "/proc/pressure/io"};
  for (u32 i = 0; i < 3; ++i)
    pressure_fd[i] = open_file(AT_CWD, pressure_paths[i], RDONLY, 0);
  check(cpu_fd, "cannot open /proc/stat");
  check(mem_fd, "cannot open /proc/meminfo");
  u64 term = 1ULL << (15 - 1); /* SIGTERM */
  check(call4(A_mask, 0, (long)&term, 0, 8), "cannot block SIGTERM");
  shutdown_fd = (int)call4(A_signal_fd, -1, (long)&term, 8, CLOEXEC);
  check(shutdown_fd, "cannot watch SIGTERM");
#elif defined(__APPLE__)
  struct kevent term;
  EV_SET(&term, SIGTERM, EVFILT_SIGNAL, EV_ADD, 0, 0, 0);
  signal(SIGTERM, SIG_IGN);
  shutdown_fd = kqueue();
  check(kevent(shutdown_fd, &term, 1, 0, 0, 0), "cannot watch SIGTERM");
#else
  AcquireSRWLockExclusive(&busy);
#endif
  u64 next = clock_ns(1), next_publish = next,
      next_flush = next + 60000000000ULL;
  for (;;) {
    collect();
    update_tiers();
#ifdef __linux__
    if (cpu_added)
      restart_for_new_cpu();
#endif
    u64 now = clock_ns(1);
    if (now >= next_flush) {
      flush_pending();
      next_flush = now + 60000000000ULL;
    }
    if (now >= next_publish) {
      rediscover_disks();
      publish_live();
      next_publish = now + (u64)publish * 1000000;
    }
    next += (u64)interval * 1000000;
    now = clock_ns(1);
    if (next <= now)
      next += ((now - next) / ((u64)interval * 1000000) + 1) *
              ((u64)interval * 1000000);
    wait_for_sample(next);
  }
}
