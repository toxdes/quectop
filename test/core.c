#ifdef QUECTOP_TEST_FREESTANDING
#define entry probe_entry
#endif
/* The wall-clock guard asks the kernel whether NTP has synchronized the
 * clock; tests choose the answer. */
#define QUECTOP_CLOCK_SYNCHRONIZED
static int test_synchronized;
static int clock_synchronized(void) { return test_synchronized; }
#define QUECTOP_VERSION "test"
#include "../main.c"
#ifdef QUECTOP_TEST_FREESTANDING
#undef entry
#else
#include <stddef.h>
#include "../darwin/sensor_values.h"

static void check_darwin_sensors(void) {
  double hottest = 0;
  add_temperature(&hottest, smc_celsius((u8[]){40, 128}, 2));
  add_temperature(&hottest, smc_celsius((u8[]){0, 0, 0x48, 0x42}, 4));
  add_temperature(&hottest, smc_celsius((u8[]){255, 0}, 2));
  add_temperature(&hottest, __builtin_nan(""));
  add_temperature(&hottest, 151);
  add_temperature(&hottest, 0);
  add_temperature(&hottest, 8);
  add_temperature(&hottest, 10);
  if (hottest != 50)
    fail("Darwin temperature decoding and invalid sensors");
  struct frequency_table table = {0};
  u8 pairs[16] = {0};
  for (u32 unit = 1000; unit <= 1000000; unit *= 1000) {
    store_le32(pairs, 600 * unit);
    store_le32(pairs + 8, 3200 * unit);
    if (!decode_frequencies(&table, pairs, sizeof(pairs)) ||
        table.count != 2 || table.mhz[0] != 600 || table.mhz[1] != 3200)
      fail("Darwin frequency units");
  }
  i64 prev[] = {0, 0}, sample[] = {15, 10};
  if (active_mhz(&table, prev, sample, 0) || active_mhz(&table, prev, sample, 1))
    fail("Darwin initial or idle interval");
  sample[0] += 1;
  sample[1] += 3;
  if (active_mhz(&table, prev, sample, 1) != 2550)
    fail("Darwin residency-weighted mean");
  sample[1] = 0;
  if (active_mhz(&table, prev, sample, 1))
    fail("Darwin clock counter reset");
  sample[0]++;
  if (active_mhz(&table, prev, sample, 1) != 600)
    fail("Darwin clock recovery");
  store_le32(pairs + 8, 0);
  if (decode_frequencies(&table, pairs, 15) || decode_frequencies(&table, pairs, 16))
    fail("Darwin malformed frequency table");
}
#endif

static long fixture_input(const char *name, const char *contents) {
  long fd = temporary_output(directory_fd, name);
  check(fd, "sampling fixture output");
  write_all(fd, contents, length(contents));
  call4(N_close, fd, 0, 0, 0);
  fd = openat(directory_fd, name, RDONLY, 0);
  check(fd, "sampling fixture input");
  return fd;
}

static void check_sampling(void) {
  for (u32 step = 0; step < 4; ++step) {
    /* time_in_state: a baseline, 30 ticks at 2 GHz, an idle policy, then a
     * statistics reset. */
    static const char *const states[4] = {"1000 10\n2000 0\n",
                                          "1000 10\n2000 30\n",
                                          "1000 10\n2000 30\n", "1000 1\n"};
    if (frequency_count)
      frequencies[0].stats = fixture_input(".frequency", states[step]);
    /* Step 1 adds 20 OOM kills and 20 swapped pages; step 2 lacks oom_kill;
     * step 3 resets the swap counters. */
    static const char *const vmstat[4] = {
        "pswpin 10\npswpout 5\noom_kill 1\n",
        "pswpin 20\npswpout 15\noom_kill 21\n", "pswpin 20\npswpout 15\n",
        "oom_kill 30\npswpin 1\npswpout 1\n"};
    vmstat_fd = fixture_input(".vmstat", vmstat[step]);
    mem_fd = fixture_input(
        ".memory",
        step == 0
            ? "MemTotal: 1000 kB\nMemAvailable: 250 kB\nSwapTotal: 500 "
              "kB\nSwapFree: 125 kB\n"
            : "MemTotal: 1000 kB\nMemAvailable: 500 kB\nSwapTotal: 500 kB\n");
    temp_fd =
        fixture_input(".temperature", step == 0 ? "-12345\n" : "unavailable\n");
    char line[128] = {0};
    if (interface_count && step != 2) {
      unsigned long n = length(networks[0].name);
      const char *counters = step == 0
                                 ? ": 1000 0 0 0 0 0 0 0 2000 0 0 0 0 0 0 0\n"
                                 : ": 3000 0 0 0 0 0 0 0 5000 0 0 0 0 0 0 0\n";
      memcpy(line, networks[0].name, n);
      memcpy(line + n, counters, length(counters) + 1);
    }
    net_fd = fixture_input(".network", line);
    /* sda: 8 sectors read, 16 written, 500 busy ms and two I/Os taking 10 ms
     * per step; partitions and unknown drives are ignored. Step 2 removes
     * it. */
    static const char *const drive_steps[4] = {
        "   8       0 sda 1 0 100 4 1 0 200 6 0 1000 0\n"
        "   8       1 sda1 1 0 100 4 1 0 200 6 0 1000 0\n",
        "   8       0 sda 2 0 108 9 2 0 216 11 0 1500 0\n"
        "   8      16 sdb 2 0 108 0 2 0 216 0 0 1500 0\n",
        "   8      16 sdb 2 0 108 0 2 0 216 0 0 1500 0\n",
        "   8       0 sda 3 0 116 0 3 0 232 0 0 2000 0\n"};
    diskstats_fd = fixture_input(".diskstats", drive_steps[step]);
    /* cpu: 10% stalled; memory: jump beyond the interval caps at 100%;
     * io: a counter that runs backwards is unavailable. Step 2 removes PSI,
     * so step 3 needs a fresh baseline. */
    static const char *const pressure[4][3] = {
        {"some avg10=0.00 avg60=0.00 avg300=0.00 total=1000\nfull avg10=0.00 "
         "avg60=0.00 avg300=0.00 total=7\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=1000\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=9000\n"},
        {"some avg10=9.00 avg60=0.00 avg300=0.00 total=101000\nfull avg10=0.00 "
         "avg60=0.00 avg300=0.00 total=7\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=9000000\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=8000\n"},
        {"", "unavailable\n", "full avg10=0.00 total=1\n"},
        {"some avg10=0.00 avg60=0.00 avg300=0.00 total=200000\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=200000\n",
         "some avg10=0.00 avg60=0.00 avg300=0.00 total=200000\n"}};
    for (u32 i = 0; i < 3; ++i)
      pressure_fd[i] = fixture_input(".pressure", pressure[step][i]);
    last_mono = clock_ns(7) - 1000000000ULL;
    collect();
    if (is_valid(pressure_index) != (step == 1) ||
        (step == 1 && latest.value.small[pressure_index] != 100) ||
        is_valid(pressure_index + 1) != (step == 1) ||
        (step == 1 && latest.value.small[pressure_index + 1] != 1000) ||
        is_valid(pressure_index + 2))
      fail("PSI stall shares, clamping, regression and missing data");
    if (!is_valid(memory_index) || memory_kib != 1000 ||
        latest.value.small[memory_index] != (step == 0 ? 750 : 500))
      fail("memory sampling and replacement");
    if (swap_kib != 500 || is_valid(swap_index) != (step == 0) ||
        (step == 0 && latest.value.small[swap_index] != 750))
      fail("swap sampling and missing free counter");
    if (is_valid(temp_index) != (step == 0) ||
        (step == 0 && latest.value.small[temp_index] != TEMP_BIAS - 123))
      fail("negative temperature and unavailable replacement");
    if (frequency_count &&
        (is_valid(frequency_index) != (step == 1) ||
         (step == 1 && latest.value.small[frequency_index] != 2)))
      fail("average frequency, idle policy and reset");
    if (is_valid(oom_index) != (step == 1) ||
        (step == 1 && latest.value.small[oom_index] != 15))
      fail("OOM kills, saturation and missing counter");
    u64 swapped = latest.value.net[swap_activity_index - small_count];
    if (is_valid(swap_activity_index) != (step == 1 || step == 2) ||
        (step == 1 && (swapped < 81000000 || swapped > 81920000)) ||
        (step == 2 && swapped))
      fail("swap activity rate and reset");
    if (interface_count &&
        (is_valid(small_count) != (step == 1) ||
         is_valid(small_count + 1) != (step == 1) ||
         (step == 1 && (!latest.value.net[0] || !latest.value.net[1]))))
      fail("network baselines, rates, disappearance and return");
    u32 read = small_count + 2 * interface_count;
    if (is_valid(drive_index) != (step == 1) || is_valid(read) != (step == 1) ||
        is_valid(read + 1) != (step == 1) ||
        (step == 1 && (latest.value.small[drive_index] < 490 ||
                       latest.value.small[drive_index] > 500 ||
                       latest.value.net[2 * interface_count] < 4000000 ||
                       latest.value.net[2 * interface_count] > 4096000 ||
                       latest.value.net[2 * interface_count + 1] < 8000000 ||
                       latest.value.net[2 * interface_count + 1] > 8192000)))
      fail("drive baselines, rates, busy share, disappearance and return");
    if (is_valid(latency_index) != (step == 1) ||
        (step == 1 &&
         latest.value.net[latency_index - small_count] != 5000000))
      fail("drive latency per completed I/O");
  }
  /* Millisecond counters are 32-bit and wrap. */
  static const char *const wraps[2] = {
      "   8       0 sda 10 0 100 4294967290 10 0 200 0 0 4294967000 0\n",
      "   8       0 sda 11 0 108 4 11 0 216 0 0 500 0\n"};
  for (u32 step = 0; step < 2; ++step) {
    diskstats_fd = fixture_input(".diskstats", wraps[step]);
    last_mono = clock_ns(7) - 1000000000ULL;
    collect();
  }
  if (!is_valid(drive_index) || latest.value.small[drive_index] < 780 ||
      latest.value.small[drive_index] > 796 ||
      latest.value.net[latency_index - small_count] != 5000000)
    fail("wrapping drive millisecond counters");
  if (frequency_count) {
    frequencies[0].stats = -1;
    frequencies[0].fd = fixture_input(".frequency", "1001\n");
    memset(latest.valid, 0, (metrics + 7) / 8);
    collect_frequencies();
    if (!is_valid(frequency_index) || latest.value.small[frequency_index] != 1)
      fail("point frequency rounding");
    if (frequency_bits < 16) { /* a boost past the advertised limit */
      frequencies[0].fd = fixture_input(".frequency", "65535000\n");
      memset(latest.valid, 0, (metrics + 7) / 8);
      collect_frequencies();
      if (is_valid(frequency_index))
        fail("frequency wider than its field");
    }
  }
  if (latency_pack(0) || latency_pack(1) != 1 || latency_pack(500) != 1 ||
      latency_pack(1000) != 21 || latency_pack(5000000) != 267 ||
      latency_pack(~0ULL) != 511)
    fail("latency encoding");
}

/* After publication: a wall clock behind stored history must not overwrite it
 * until the clock is synchronized. Runs last; it stores nothing. */
static void check_clock_guard(void) {
  for (u32 i = 1; i < TIERS; ++i)
    if (!committed[i] || newest_stored(&tiers[i]) != committed[i] ||
        newest[i] != committed[i])
      fail("startup scan finds the newest stored window");
  test_synchronized = 0;
  for (u32 i = 0; i < TIERS; ++i)
    if (may_store(i, newest[i]) || may_store(i, newest[i] - tiers[i].width) ||
        !may_store(i, newest[i] + tiers[i].width))
      fail("unsynchronized clock behind stored history");
  /* The clock steps back a day; open windows are discarded first so that
   * every window closed below is dated before stored history. */
  for (u32 i = 0; i < TIERS; ++i)
    tiers[i].active.start = 0;
  u32 back = newest[TIERS - 1] - 86400, before[TIERS],
      pending_before = pending_count;
  memcpy(before, committed, sizeof(before));
  for (u32 step = 0; step < 4; ++step) {
    latest.sec = back + step * tiers[TIERS - 1].width;
    update_tiers();
  }
  for (u32 i = 0; i < TIERS; ++i)
    if (before[i] != committed[i] || pending_count != pending_before)
      fail("windows dated before stored history were stored");
  test_synchronized = 1;
  if (!may_store(0, newest[0] - tiers[0].width))
    fail("synchronized clock stores");
}

/* Real CPU discovery/parsing and packed ring I/O, with deterministic inputs. */
int main(int argc, char **argv) {
#ifndef QUECTOP_TEST_FREESTANDING
  check_darwin_sensors();
#endif
  if (argc != 6)
    return 2;
  directory_fd = openat(AT_CWD, argv[1], RDONLY | DIRECTORY, 0);
  check(directory_fd, "test directory");
  live_directory_fd = directory_fd;
  cpu_fd = openat(AT_CWD, argv[2], RDONLY, 0);
  check(cpu_fd, "CPU fixture");
  net_fd = openat(AT_CWD, "/proc/net/dev", RDONLY, 0);
  mounts_fd = openat(AT_CWD, "/proc/self/mounts", RDONLY, 0);
  check(net_fd, "network discovery input");
  check(mounts_fd, "mount discovery input");
  diskstats_fd = fixture_input(".diskstats", "   8       0 sda 0 0 0 0 0 0 0 0 0 0 0\n");
  drive_option = "sda";
  read_host_name();
  initialize_topology();
  if (drive_count != 1 || !tracked_drive("sda") || tracked_drive("sdb"))
    fail("--drive selects exactly one drive");
  open_history();
  collect_cpu();
  if (is_valid(overall_index))
    fail("first CPU sample must be unavailable");
  cpu_fd = openat(AT_CWD, argv[3], RDONLY, 0);
  check(cpu_fd, "second CPU fixture");
  collect_cpu();
  u64 even = (core_count + 1) / 2, odd = core_count / 2,
      total = even * 100 + odd * 900;
  if (!is_valid(overall_index) || latest.value.small[overall_index] !=
                                      percentage(even * 90 + odd * 10, total))
    fail("weighted overall CPU");
  for (u32 i = 0; i < core_count; ++i)
    if (!is_valid(i) || latest.value.small[i] != (i % 2 ? 11 : 900))
      fail("per-core CPU value");
  if (!is_valid(iowait_index) ||
      latest.value.small[iowait_index] != percentage(odd * 10, total))
    fail("aggregate I/O wait");
  if (!is_valid(steal_index) ||
      latest.value.small[steal_index] != percentage(odd * 100, total))
    fail("aggregate steal");
  cpu_fd = openat(AT_CWD, argv[4], RDONLY, 0);
  check(cpu_fd, "offline CPU fixture");
  memset(latest.valid, 0, (metrics + 7) / 8);
  collect_cpu();
  if (is_valid(core_count - 1) || !is_valid(overall_index))
    fail("offline CPU validity");
  cpu_fd = openat(AT_CWD, argv[5], RDONLY, 0);
  check(cpu_fd, "returning CPU fixture");
  memset(latest.valid, 0, (metrics + 7) / 8);
  collect_cpu();
  if (is_valid(core_count - 1) || !is_valid(overall_index))
    fail("returning CPU needs fresh baseline");
  cpu_fd = fixture_input(".added", "cpu  1 1 1 1 1 1 1 1\ncpu4095 1 1 1 1 1 1 1 1\n");
  collect_cpu();
  if (!cpu_added)
    fail("an added CPU requests a restart");
  cpu_added = 0;
  cpu_fd = openat(AT_CWD, argv[5], RDONLY, 0);
  check(cpu_fd, "returning CPU fixture");
  check_sampling();
  if (tracked_interface("lo"))
    fail("default tracking excludes device-less interfaces");
  interface = "lo";
  if (!tracked_interface("lo") || tracked_interface("eth0"))
    fail("--interface selects exactly one interface");
  interface = 0;
  if (network_pack(8500000000ULL) != (850 | (2 << 10) | (2 << 12)))
    fail("8.50 MB/s encoding");
  if (network_pack(100000000ULL) != (100 | (1 << 12)))
    fail("100 KB/s encoding");
  if (network_pack(999950000ULL) != (100 | (2 << 10) | (2 << 12)))
    fail("network unit boundary");
  const u32 slow_bucket_samples = 5184000;
  u64 wide = 10000000000000ULL * slow_bucket_samples;
  if (rounded_mean(wide, 2, slow_bucket_samples) != 10000000000000ULL ||
      rounded_mean(wide + slow_bucket_samples / 2, 2, slow_bucket_samples) != 10000000000001ULL ||
      network_rate(~0ULL, 0, 1) != NETWORK_MILLI_MAX)
    fail("wide network mean and saturation");
  if (publication_spacing(3600000, 30000) != 3600000 ||
      publication_spacing(250, 1000) != 1000 || publication_spacing(300, 1000) != 1200)
    fail("publication spacing follows sample intervals");
  if (resume_cursor(20000, 10, 24000) != 20000 - (points - 1) * 10 ||
      resume_cursor(20000, 10, 19980) != 19990 || resume_cursor(20000, 10, 19990))
    fail("resume cursor rejects a future watermark");
  for (u8 state = HUB_CONNECTING; state <= HUB_RESUMING; ++state) {
    hub_state = state;
    hub_retry_at = 0;
    wait_for_sample(clock_ns(1) + 10000000ULL);
    if (hub_state != HUB_IDLE)
      fail("uplink setup phases must expire");
  }
  hub_state = HUB_OFF;
  memory_kib = core_count == 1 ? 65536 : 2147483648ULL;
  swap_kib = 1048576;
  u16 overall = percentage(even * 90 + odd * 10, total);
  /* Long enough to close a window in every tier, 365d included. */
  for (u32 elapsed = 0; elapsed <= 40000; elapsed += 5) {
    memset(latest.valid, 255, (metrics + 7) / 8);
    latest.sec = 1700000000 + elapsed;
    for (u32 k = 0; k < small_count; ++k)
      latest.value.small[k] = (u16)(100 + (k % 8) * 10);
    latest.value.small[overall_index] = overall;
    latest.value.small[oom_index] = 1;
    latest.value.small[temp_index] = TEMP_BIAS + 542;
    latest.value.net[swap_activity_index - small_count] = 8500000000ULL;
    for (u32 i = 0; i < drive_count; ++i)
      latest.value.net[latency_index - small_count + i] = 5000000;
    for (u32 i = 0; i < interface_count + drive_count; ++i) {
      latest.value.net[2 * i] = 8500000000ULL;
      latest.value.net[2 * i + 1] = 100000000ULL;
    }
    if (elapsed == 50 || elapsed == 39050)
      latest.value.small[0] = 1000;
    update_tiers();
  }
  publish_disks();
  publish_live();
  check_clock_guard();
  return 0;
}

#ifdef QUECTOP_TEST_FREESTANDING
void entry(long *stack) { finish(main((int)stack[0], (char **)(stack + 1))); }
#endif
