/* Device discovery, counter baselines, and resource sampling. */
enum counter_state { COUNTER_BASELINE = 1, COUNTER_SEEN = 2 };
#ifdef __APPLE__
struct cpu_counters { u32 ticks[4]; };
#elif defined(_WIN32)
struct cpu_counters {
  u64 idle, kernel, user;
};
#else
struct cpu_counters {
  u64 total, idle, iowait, steal;
};
_Static_assert(sizeof(struct cpu_counters) == 4 * sizeof(u64),
               "CPU baseline storage size");
#endif
struct net_state {
#ifdef _WIN32
  u64 luid;
#endif
  u64 previous[2];
  char name[16];
  u8 state;
};
/* The /proc/diskstats counters, which other platforms convert to: bytes read,
 * bytes written, busy ms, completed I/Os and ms spent on them. */
struct drive_state {
#ifndef __linux__
  long source; /* 0 until opened */
#endif
  u64 previous[5];
  char name[DRIVE_NAME_MAX + 1];
  u8 state;
};
#ifdef __linux__
/* stats is cpufreq's time_in_state, which yields the interval's average;
 * without it, fd is a point reading. */
struct frequency {
  long fd, stats;
  u64 time, weighted;
  u32 cpu;
  u8 hardware;
};
static u32 *cpu_ids;
#endif
static u8 *cpu_state;
static struct cpu_counters *previous_core;
static struct net_state *networks;
#ifdef __linux__
static struct frequency *frequencies;
#endif
static struct drive_state *drives;
static u32 interface_count, frequency_count, drive_count;
static const char *interface;
static const char *drive_option;
static u64 network_rate(u64 current, u64 old, u64 elapsed_ms);
#ifdef __APPLE__
static u64 last_mono, memory_kib, swap_kib;
static void record_drive(u32 i, const u64 current[5], u64 elapsed);
#include "darwin/sampling.h"
#elif defined(_WIN32)
static u64 last_mono, memory_kib, swap_kib;
static void record_drive(u32 i, const u64 current[5], u64 elapsed);
#include "windows/sampling.h"
#else
#include "linux/sampling.h"
#endif
static u64 network_rate(u64 current, u64 old, u64 elapsed_ms) {
  u64 delta = current - old;
  u64 whole = delta / elapsed_ms;
  if (whole >= NETWORK_MILLI_MAX / 1000000ULL)
    return NETWORK_MILLI_MAX;
  return whole * 1000000ULL +
         delta % elapsed_ms * 1000000ULL / elapsed_ms;
}
#ifndef __linux__
/* As the Linux collect_drives, which stays separate so that its code
 * does not change. macOS has no counter for time with requests in flight. */
static void record_drive(u32 i, const u64 current[5], u64 elapsed) {
  struct drive_state *d = &drives[i];
  if (d->state && current[3] > d->previous[3]) {
    u64 ms = (u32)(current[4] - d->previous[4]);
    latest.value.net[latency_index - small_count + i] =
        ms * 1000000 / (current[3] - d->previous[3]);
    set_valid(latency_index + i);
  }
  if (d->state && elapsed && current[0] >= d->previous[0] &&
      current[1] >= d->previous[1]) {
#ifndef __APPLE__
    u64 busy = (u32)(current[2] - d->previous[2]);
    latest.value.small[drive_index + i] =
        percentage(busy < elapsed ? busy : elapsed, elapsed);
    set_valid(drive_index + i);
#endif
    for (u32 k = 0; k < 2; ++k) {
      u32 rate = 2 * (interface_count + i) + k;
      latest.value.net[rate] = network_rate(current[k], d->previous[k], elapsed);
      set_valid(small_count + rate);
    }
  }
  memcpy(d->previous, current, sizeof(d->previous));
  d->state = COUNTER_BASELINE;
}
#endif
static void collect(void) {
  memset(latest.valid, 0, (metrics + 7) / 8);
  memset(latest.value.small, 0, small_count * sizeof(u16));
  memset(latest.value.net, 0, (unsigned long)rate_count * sizeof(u64));
  u64 now = clock_ns(0) / 1000000000ULL;
  if (now > 0xffffffffULL)
    fail("timestamp exceeds schema timestamp range");
  latest.sec = (u32)now;
  u64 mono = clock_ns(7),
      elapsed = mono > last_mono ? (mono - last_mono) / 1000000 : 0;
  collect_cpu();
  collect_memory();
#ifdef __linux__
  collect_pressure(mono > last_mono && last_mono ? (mono - last_mono) / 1000 : 0);
#endif
  refresh_disks(mono);
#ifndef _WIN32
  collect_temperature();
#endif
#if !defined(__APPLE__) || defined(__arm64__)
  collect_frequencies();
#endif
  collect_networks(elapsed);
  collect_drives(elapsed);
#ifndef _WIN32
  collect_vmstat(elapsed);
#endif
  last_mono = mono;
}
