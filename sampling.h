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
#ifdef __APPLE__
static u64 last_mono, memory_kib, swap_kib;
static u64 network_rate(u64 current, u64 old, u64 elapsed_ms);
static void record_drive(u32 i, const u64 current[5], u64 elapsed);
#include "darwin/sampling.h"
#elif defined(_WIN32)
static u64 last_mono, memory_kib, swap_kib;
static u64 network_rate(u64 current, u64 old, u64 elapsed_ms);
static void record_drive(u32 i, const u64 current[5], u64 elapsed);
#include "windows/sampling.h"
#else
static u64 previous_cpu[8], previous_pressure[3], last_mono, memory_kib,
    swap_kib, previous_oom, previous_swapped, page_bytes = 4096;
static int aggregate_valid, cpu_added;
static u8 pressure_seen, vmstat_seen;
static long vmstat_fd = -1;

static void frequency_path(char *dest, u32 cpu, const char *name) {
  const char base[] = "/sys/devices/system/cpu/cpu";
  memcpy(dest, base, sizeof(base) - 1);
  char *p = decimal(dest + sizeof(base) - 1, cpu);
  const char mid[] = "/cpufreq/";
  memcpy(p, mid, sizeof(mid) - 1);
  p += sizeof(mid) - 1;
  memcpy(p, name, length(name) + 1);
}
static int frequency_probe(u32 cpu, struct frequency *out, u32 *maximum) {
  char path[128];
  u64 first, khz;
  frequency_path(path, cpu, "affected_cpus");
  if (scalar_path(path, &first) && first != cpu)
    return 0; /* Read each shared-clock policy only once. */
  frequency_path(path, cpu, "cpuinfo_max_freq");
  if (!scalar_path(path, &khz) || !khz || khz > 65535000ULL)
    return 0;
  u32 mhz = (u32)((khz + 999) / 1000);
  if (mhz > *maximum)
    *maximum = mhz;
  if (out) {
    out->cpu = cpu;
    out->hardware = 1;
    out->time = out->weighted = 0;
    frequency_path(path, cpu, "stats/time_in_state");
    out->stats = openat(AT_CWD, path, RDONLY, 0);
    if (out->stats >= 0 && read_proc(out->stats)) {
      out->fd = -1;
      out->hardware = 0;
      return 1;
    }
    if (out->stats >= 0)
      call4(N_close, out->stats, 0, 0, 0);
    out->stats = -1;
    frequency_path(path, cpu, "cpuinfo_cur_freq");
    out->fd = openat(AT_CWD, path, RDONLY, 0);
    if (out->fd < 0) {
      out->hardware = 0;
      frequency_path(path, cpu, "scaling_cur_freq");
      out->fd = openat(AT_CWD, path, RDONLY, 0);
    }
  }
  return 1;
}
static int network_name(const char **line, char name[16]) {
  const char *p = *line;
  while (*p == ' ' || *p == '\t')
    ++p;
  u32 n = 0;
  while (*p && *p != ':' && n < 15)
    name[n++] = *p++;
  if (*p != ':' || !n)
    return 0;
  name[n] = 0;
  *line = p + 1;
  return 1;
}
/* Default: device-backed interfaces only, skipping bridges, veth and tunnels. */
static int tracked_interface(const char *name) {
  if (interface)
    return equal(interface, name);
  char path[48];
  const char base[] = "/sys/class/net/", leaf[] = "/device";
  unsigned long n = length(name);
  memcpy(path, base, sizeof(base) - 1);
  memcpy(path + sizeof(base) - 1, name, n);
  memcpy(path + sizeof(base) - 1 + n, leaf, sizeof(leaf));
  long fd = openat(AT_CWD, path, RDONLY | DIRECTORY, 0);
  if (fd < 0)
    return 0;
  call4(N_close, fd, 0, 0, 0);
  return 1;
}
static u32 discover_networks(int populate) {
  stream_rewind(net_fd);
  const char *p;
  u32 n = 0, bytes = 0;
  while ((p = stream_line())) {
    char name[16];
    if (!network_name(&p, name) || !tracked_interface(name))
      continue;
    if (populate) {
      if (n == interface_count)
        fail("network topology changed during startup");
      memcpy(networks[n].name, name, length(name) + 1);
    }
    bytes += 1 + (u32)length(name);
    if (++n > 65535)
      fail("too many network interfaces");
  }
  if (populate && n != interface_count)
    fail("network topology changed during startup");
  if (!populate)
    interface_count = n;
  return bytes;
}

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
/* As the Linux collect_drives below, which stays separate so that its code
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
#else
/* Default: non-removable, writable whole disks with a backing device, which
 * skips partitions, loop, ram, zram, device-mapper, optical and eMMC boot
 * areas. Drives attached later are ignored until a new layout. */
static int sysfs_block_flag(const char *name, const char *leaf, u64 *value) {
  char path[64];
  const char base[] = "/sys/block/";
  unsigned long n = length(name), m = length(leaf);
  memcpy(path, base, sizeof(base) - 1);
  memcpy(path + sizeof(base) - 1, name, n);
  memcpy(path + sizeof(base) - 1 + n, leaf, m + 1);
  if (!value) {
    long fd = openat(AT_CWD, path, RDONLY | DIRECTORY, 0);
    if (fd < 0)
      return 0;
    call4(N_close, fd, 0, 0, 0);
    return 1;
  }
  return scalar_path(path, value);
}
static int tracked_drive(const char *name) {
  if (drive_option)
    return equal(drive_option, name);
  u64 removable, read_only;
  return sysfs_block_flag(name, "/device", 0) &&
         sysfs_block_flag(name, "/removable", &removable) && !removable &&
         sysfs_block_flag(name, "/ro", &read_only) && !read_only;
}
/* "MAJOR MINOR NAME" then counters; 0 for malformed or oversized names. */
static int drive_name(const char **line, char name[DRIVE_NAME_MAX + 1]) {
  u64 ignored;
  const char *p = *line;
  if (!number(&p, &ignored) || !number(&p, &ignored))
    return 0;
  while (*p == ' ' || *p == '\t')
    ++p;
  u32 n = 0;
  while (*p && *p != ' ' && *p != '\t') {
    if (n == DRIVE_NAME_MAX || *p == '/')
      return 0;
    name[n++] = *p++;
  }
  name[n] = 0;
  *line = p;
  return n != 0;
}
static u32 discover_drives(int populate) {
  if (diskstats_fd < 0)
    return 0;
  stream_rewind(diskstats_fd);
  const char *p;
  u32 n = 0, bytes = 0;
  while ((p = stream_line())) {
    char name[DRIVE_NAME_MAX + 1];
    if (!drive_name(&p, name) || !tracked_drive(name))
      continue;
    if (populate) {
      if (n == drive_count)
        fail("drive topology changed during startup");
      memcpy(drives[n].name, name, length(name) + 1);
    }
    bytes += 1 + (u32)length(name);
    if (++n > 65535)
      fail("too many drives");
  }
  if (populate && n != drive_count)
    fail("drive topology changed during startup");
  if (!populate)
    drive_count = n;
  return bytes;
}
static void collect_drives(u64 elapsed) {
  if (!drive_count)
    return;
  for (u32 i = 0; i < drive_count; ++i)
    drives[i].state &= COUNTER_BASELINE;
  stream_rewind(diskstats_fd);
  const char *p;
  while ((p = stream_line())) {
    char name[DRIVE_NAME_MAX + 1];
    if (!drive_name(&p, name))
      continue;
    u32 i = 0;
    while (i < drive_count && !equal(drives[i].name, name))
      ++i;
    if (i == drive_count)
      continue;
    u64 values[10];
    u32 k = 0;
    while (k < 10 && number(&p, &values[k]))
      ++k;
    if (k < 10)
      continue;
    /* Fields 3 and 7: sectors read and written, always 512 bytes. Fields 1
     * and 5 count completed reads and writes, 4 and 8 their milliseconds,
     * and 10 busy milliseconds. Millisecond fields are 32-bit and wrap. */
    u64 current[5] = {values[2] * 512, values[6] * 512, (u32)values[9],
                      values[0] + values[4], (u32)(values[3] + values[7])};
    struct drive_state *d = &drives[i];
    if ((d->state & COUNTER_BASELINE) && current[3] > d->previous[3]) {
      u64 ms = (u32)(current[4] - d->previous[4]);
      latest.value.net[latency_index - small_count + i] =
          ms * 1000000 / (current[3] - d->previous[3]);
      set_valid(latency_index + i);
    }
    if ((d->state & COUNTER_BASELINE) && elapsed &&
        current[0] >= d->previous[0] && current[1] >= d->previous[1]) {
      u64 busy = (u32)(current[2] - d->previous[2]);
      latest.value.small[drive_index + i] =
          percentage(busy < elapsed ? busy : elapsed, elapsed);
      latest.value.net[2 * interface_count + 2 * i] =
          network_rate(current[0], d->previous[0], elapsed);
      latest.value.net[2 * interface_count + 2 * i + 1] =
          network_rate(current[1], d->previous[1], elapsed);
      set_valid(drive_index + i);
      set_valid(small_count + 2 * interface_count + 2 * i);
      set_valid(small_count + 2 * interface_count + 2 * i + 1);
    }
    memcpy(d->previous, current, sizeof(current));
    d->state |= COUNTER_SEEN;
  }
  for (u32 i = 0; i < drive_count; ++i)
    drives[i].state =
        (drives[i].state & COUNTER_SEEN) ? COUNTER_BASELINE : 0;
}
static void collect_cpu(void) {
  stream_rewind(cpu_fd);
  const char *p;
  u32 slot = 0;
  int aggregate = 0;
  for (u32 i = 0; i < core_count; ++i)
    cpu_state[i] &= COUNTER_BASELINE;
  while ((p = stream_line())) {
    int whole = prefix(p, "cpu ");
    if (whole) {
      p += 4;
      aggregate = 1;
    } else {
      p += 3;
      u64 id;
      if (!number(&p, &id))
        fail("invalid CPU ID");
      while (slot < core_count && cpu_ids[slot] < id)
        ++slot;
      if (slot == core_count || cpu_ids[slot] != id) {
        cpu_added = 1; /* The monitor restarts to convert history. */
        continue;
      }
    }
    u64 current[8], total = 0;
    for (u32 k = 0; k < 8; ++k) {
      if (!number(&p, &current[k]))
        fail("invalid CPU counters");
      total += current[k];
    }
    if (whole) {
      u64 delta[8], elapsed = 0;
      int valid = aggregate_valid;
      for (u32 k = 0; k < 8; ++k) {
        if (current[k] < previous_cpu[k] && k != 4)
          valid = 0;
        delta[k] =
            current[k] >= previous_cpu[k] ? current[k] - previous_cpu[k] : 0;
        elapsed += delta[k];
      }
      if (valid && elapsed) {
        latest.value.small[overall_index] =
            percentage(elapsed - delta[3] - delta[4] - delta[7], elapsed);
        latest.value.small[user_index] =
            percentage(delta[0] + delta[1], elapsed);
        latest.value.small[system_index] =
            percentage(delta[2] + delta[5] + delta[6], elapsed);
        latest.value.small[iowait_index] = percentage(delta[4], elapsed);
        latest.value.small[steal_index] = percentage(delta[7], elapsed);
        set_valid(overall_index);
        set_valid(user_index);
        set_valid(system_index);
        set_valid(iowait_index);
        set_valid(steal_index);
      }
      memcpy(previous_cpu, current, sizeof(current));
      aggregate_valid = 1;
    } else {
      struct cpu_counters *old = &previous_core[slot];
      if ((cpu_state[slot] & COUNTER_BASELINE) && total >= old->total &&
          current[3] >= old->idle) {
        u64 elapsed = total - old->total +
                      (old->iowait > current[4] ? old->iowait - current[4] : 0);
        u64 idle = current[3] - old->idle +
                   (current[4] >= old->iowait ? current[4] - old->iowait : 0);
        u64 stolen = current[7] >= old->steal ? current[7] - old->steal : 0;
        if (elapsed && idle + stolen <= elapsed) {
          latest.value.small[slot] =
              percentage(elapsed - idle - stolen, elapsed);
          set_valid(slot);
        }
      }
      old->total = total;
      old->idle = current[3];
      old->iowait = current[4];
      old->steal = current[7];
      cpu_state[slot] |= COUNTER_SEEN;
      ++slot;
    }
  }
  if (!aggregate)
    fail("aggregate CPU counters missing");
  for (u32 i = 0; i < core_count; ++i)
    cpu_state[i] = (cpu_state[i] & COUNTER_SEEN) ? COUNTER_BASELINE : 0;
}
static void collect_memory(void) {
  const char *p = read_proc(mem_fd);
  u64 available = 0, memory = 0, swap_total = 0, swap_free = 0;
  int swap_found = 0, swap_free_found = 0;
  int found = 0;
  while (p && *p) {
    if (prefix(p, "MemTotal:")) {
      const char *v = p + 9;
      number(&v, &memory);
    }
    if (prefix(p, "MemAvailable:")) {
      const char *v = p + 13;
      found = number(&v, &available);
    }
    if (prefix(p, "SwapTotal:")) {
      const char *v = p + 10;
      swap_found = number(&v, &swap_total);
    }
    if (prefix(p, "SwapFree:")) {
      const char *v = p + 9;
      swap_free_found = number(&v, &swap_free);
    }
    while (*p && *p != '\n')
      ++p;
    if (*p)
      ++p;
  }
  if (!memory || !found || available > memory)
    fail("MemTotal/MemAvailable unavailable");
  memory_kib = memory;
  latest.value.small[memory_index] = percentage(memory - available, memory);
  set_valid(memory_index);
  swap_kib = swap_found ? swap_total : 0;
  if (swap_found && swap_free_found && swap_total && swap_free <= swap_total) {
    latest.value.small[swap_index] =
        percentage(swap_total - swap_free, swap_total);
    set_valid(swap_index);
  }
}

/* PSI "some" line: cumulative microseconds at least one task stalled. */
static int pressure_total(const char *p, u64 *total) {
  if (!prefix(p, "some "))
    return 0;
  for (; *p && *p != '\n'; ++p)
    if (prefix(p, "total=")) {
      p += 6;
      return number(&p, total);
    }
  return 0;
}
static void collect_pressure(u64 elapsed_us) {
  for (u32 i = 0; i < 3; ++i) {
    const char *p = read_proc(pressure_fd[i]);
    u64 total;
    if (!p || !pressure_total(p, &total)) {
      pressure_seen &= (u8)~(1U << i);
      continue;
    }
    if ((pressure_seen >> i & 1) && elapsed_us &&
        total >= previous_pressure[i]) {
      u64 stalled = total - previous_pressure[i];
      latest.value.small[pressure_index + i] =
          percentage(stalled < elapsed_us ? stalled : elapsed_us, elapsed_us);
      set_valid(pressure_index + i);
    }
    previous_pressure[i] = total;
    pressure_seen |= (u8)(1U << i);
  }
}

static void collect_temperature(void) {
  const char *p = read_proc(temp_fd);
  if (p) {
    int negative = *p == '-';
    if (negative)
      ++p;
    u64 n;
    if (number(&p, &n) && n <= 204700) {
      int tenths = (int)((n + 50) / 100);
      latest.value.small[temp_index] =
          (u16)(TEMP_BIAS + (negative ? -tenths : tenths));
      set_valid(temp_index);
    }
  }
}

/* Average kHz since the previous reading, from "kHz time" rows; 0 when the
 * policy did not run or its statistics were reset. */
static u64 average_frequency(struct frequency *f) {
  const char *p = read_proc(f->stats);
  u64 time = 0, weighted = 0, khz, ticks, average = 0;
  while (p && number(&p, &khz) && number(&p, &ticks) && *p == '\n') {
    ++p;
    time += ticks;
    weighted += khz * ticks;
  }
  if (!p || *p)
    return 0;
  if (f->time && time > f->time && weighted >= f->weighted)
    average = (weighted - f->weighted) / (time - f->time);
  f->time = time;
  f->weighted = weighted;
  return average;
}
static void collect_frequencies(void) {
  for (u32 i = 0; i < frequency_count; ++i) {
    struct frequency *f = &frequencies[i];
    const char *p = f->stats >= 0 ? "" : read_proc(f->fd);
    u64 khz = f->stats >= 0 ? average_frequency(f) : 0;
    if (p && (khz || number(&p, &khz)) && khz && khz <= 65535000ULL) {
      u32 mhz = (u32)((khz + 500) / 1000);
      if (mhz >= (1U << frequency_bits))
        continue; /* boosted past the advertised limit */
      latest.value.small[frequency_index + i] = (u16)mhz;
      set_valid(frequency_index + i);
    }
  }
}

/* OOM kills and pages swapped in or out since the previous sample. */
static void collect_vmstat(u64 elapsed) {
  if (vmstat_fd < 0)
    return;
  stream_rewind(vmstat_fd);
  u64 oom = 0, swapped = 0, n;
  u8 found = 0;
  const char *p;
  while (found != 7 && (p = stream_line())) {
    u8 bit = prefix(p, "pswpin ")     ? 1
             : prefix(p, "pswpout ")  ? 2
             : prefix(p, "oom_kill ") ? 4
                                      : 0;
    if (!bit)
      continue;
    while (*p != ' ')
      ++p;
    if (!number(&p, &n))
      continue;
    if (bit == 4)
      oom = n;
    else
      swapped += n;
    found |= bit;
  }
  if ((found & 4) && (vmstat_seen & 4) && oom >= previous_oom) {
    latest.value.small[oom_index] =
        (u16)(oom - previous_oom > 15 ? 15 : oom - previous_oom);
    set_valid(oom_index);
  }
  if ((found & 3) == 3 && (vmstat_seen & 3) == 3 && elapsed &&
      swapped >= previous_swapped) {
    latest.value.net[swap_activity_index - small_count] = network_rate(
        swapped * page_bytes, previous_swapped * page_bytes, elapsed);
    set_valid(swap_activity_index);
  }
  previous_oom = oom;
  previous_swapped = swapped;
  vmstat_seen = found;
}

static void collect_networks(u64 elapsed) {
  const char *p;
  for (u32 i = 0; i < interface_count; ++i)
    networks[i].state &= COUNTER_BASELINE;
  stream_rewind(net_fd);
  while ((p = stream_line())) {
    char name[16];
    if (!network_name(&p, name))
      continue;
    u32 i;
    for (i = 0; i < interface_count && !equal(networks[i].name, name); ++i) {
    }
    if (i == interface_count)
      continue; /* New interfaces require a new history layout. */
    u64 values[16];
    int ok = 1;
    for (u32 k = 0; k < 16; ++k)
      if (!number(&p, &values[k])) {
        ok = 0;
        break;
      }
    if (!ok)
      continue;
    struct net_state *net = &networks[i];
    if ((net->state & COUNTER_BASELINE) && elapsed &&
        values[0] >= net->previous[0] && values[8] >= net->previous[1]) {
      latest.value.net[2 * i] =
          network_rate(values[0], net->previous[0], elapsed);
      latest.value.net[2 * i + 1] =
          network_rate(values[8], net->previous[1], elapsed);
      set_valid(small_count + 2 * i);
      set_valid(small_count + 2 * i + 1);
    }
    net->previous[0] = values[0];
    net->previous[1] = values[8];
    net->state |= COUNTER_SEEN;
  }
  for (u32 i = 0; i < interface_count; ++i)
    networks[i].state =
        (networks[i].state & COUNTER_SEEN) ? COUNTER_BASELINE : 0;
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
