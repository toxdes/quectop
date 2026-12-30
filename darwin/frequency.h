/* Load private IOReport entry points only in the Apple Silicon probe. */
static struct {
  CFDictionaryRef (*group)(CFStringRef, CFStringRef, u64, u64, u64);
  CFTypeRef (*subscribe)(CFTypeRef, CFMutableDictionaryRef, CFMutableDictionaryRef *, u64, CFTypeRef);
  CFDictionaryRef (*sample)(CFTypeRef, CFDictionaryRef, CFTypeRef);
  CFStringRef (*name)(CFDictionaryRef);
  int (*count)(CFDictionaryRef);
  CFStringRef (*state)(CFDictionaryRef, int);
  i64 (*ticks)(CFDictionaryRef, int);
  CFTypeRef subscription;
  CFMutableDictionaryRef channels;
} report;

static int subscribe_cpu_states(void) {
  void *lib = dlopen("/usr/lib/libIOReport.dylib", RTLD_LAZY | RTLD_LOCAL);
  if (!lib)
    return 0;
  report.group = dlsym(lib, "IOReportCopyChannelsInGroup");
  report.subscribe = dlsym(lib, "IOReportCreateSubscription");
  report.sample = dlsym(lib, "IOReportCreateSamples");
  report.name = dlsym(lib, "IOReportChannelGetChannelName");
  report.count = dlsym(lib, "IOReportStateGetCount");
  report.state = dlsym(lib, "IOReportStateGetNameForIndex");
  report.ticks = dlsym(lib, "IOReportStateGetResidency");
  if (!report.group || !report.subscribe || !report.sample || !report.name ||
      !report.count || !report.state || !report.ticks)
    return 0;
  CFDictionaryRef group = report.group(CFSTR("CPU Stats"),
      CFSTR("CPU Core Performance States"), 0, 0, 0);
  if (!group)
    return 0;
  CFMutableDictionaryRef request = CFDictionaryCreateMutableCopy(NULL, 0, group);
  CFRelease(group);
  if (!request)
    return 0;
  report.subscription = report.subscribe(NULL, request, &report.channels, 0, NULL);
  CFRelease(request);
  if (report.subscription && report.channels)
    return 1;
  if (report.subscription)
    CFRelease(report.subscription);
  if (report.channels)
    CFRelease(report.channels);
  return 0;
}

static struct frequency_table cpu_tables[2];
static CFDataRef pmgr_data(io_registry_entry_t node, CFStringRef key) {
  CFTypeRef data = IORegistryEntryCreateCFProperty(node, key, NULL, 0);
  if (data && CFGetTypeID(data) != CFDataGetTypeID()) {
    CFRelease(data);
    return NULL;
  }
  return data;
}
static void read_frequency_tables(io_registry_entry_t node) {
  /* acc-clusters pairs a voltage table index with each cluster type. */
  unsigned indices[] = {1, 5};
  CFDataRef clusters = pmgr_data(node, CFSTR("acc-clusters"));
  if (clusters) {
    const u8 *data = CFDataGetBytePtr(clusters);
    int low = 256, high = -1;
    for (CFIndex i = 0; i + 8 <= CFDataGetLength(clusters); i += 8) {
      if (data[i + 1] < low) {
        low = data[i + 1];
        indices[0] = data[i];
      }
      if (data[i + 1] > high) {
        high = data[i + 1];
        indices[1] = data[i];
      }
    }
    CFRelease(clusters);
    if (low >= high) {
      indices[0] = 1;
      indices[1] = 5;
    }
  }
  for (u32 i = 0; i < 2; ++i) {
    CFStringRef key = CFStringCreateWithFormat(NULL, NULL,
        CFSTR("voltage-states%u-sram"), indices[i]);
    CFDataRef data = pmgr_data(node, key);
    CFRelease(key);
    if (data) {
      decode_frequencies(&cpu_tables[i], CFDataGetBytePtr(data), CFDataGetLength(data));
      CFRelease(data);
    }
  }
}
static int discover_tables(void) {
  io_iterator_t iter;
  if (IOServiceGetMatchingServices(0, IOServiceMatching("AppleARMIODevice"), &iter))
    return 0;
  io_service_t entry;
  while ((entry = IOIteratorNext(iter))) {
    io_name_t name;
    if (!IORegistryEntryGetName(entry, name) &&
        (equal(name, "pmgr") || equal(name, "pmgr-child")))
      read_frequency_tables(entry);
    IOObjectRelease(entry);
    if (cpu_tables[0].count && cpu_tables[1].count)
      break;
  }
  IOObjectRelease(iter);
  return cpu_tables[0].count && cpu_tables[1].count;
}

struct core_clock {
  CFStringRef name;
  const struct frequency_table *table;
  int offset;
  u32 slot;
  i64 previous[MAX_STATES];
};
static struct core_clock *clocks;
static int clock_baseline;

static CFArrayRef core_reports(CFDictionaryRef sample) {
  CFArrayRef rows = sample ? CFDictionaryGetValue(sample, CFSTR("IOReportChannels")) : NULL;
  return rows && CFGetTypeID(rows) == CFArrayGetTypeID() &&
         CFArrayGetCount(rows) == core_count ? rows : NULL;
}
static int clock_order(const void *a, const void *b) {
  const struct core_clock *left = a, *right = b;
  return (int)CFStringCompare(left->name, right->name, kCFCompareNumerically);
}

static int map_clocks(CFArrayRef rows) {
  u32 maximum = 0;
  int has_efficiency = 0, has_middle = 0, has_performance = 0;
  for (u32 i = 0; i < core_count; ++i) {
    CFDictionaryRef row = CFArrayGetValueAtIndex(rows, i);
    CFStringRef name = report.name(row);
    if (!name || CFGetTypeID(name) != CFStringGetTypeID())
      return 0;
    int performance = CFStringFind(name, CFSTR("PCPU"), 0).location != kCFNotFound;
    if (performance)
      has_performance = 1;
    else if (CFStringFind(name, CFSTR("ECPU"), 0).location != kCFNotFound)
      has_efficiency = 1;
    else if (CFStringFind(name, CFSTR("MCPU"), 0).location != kCFNotFound)
      has_middle = 1;
    else
      return 0;
    const struct frequency_table *table = &cpu_tables[performance];
    int offset = report.count(row) - (int)table->count;
    if (offset < 1 || offset > 3)
      return 0;
    for (int j = 0; j < offset; ++j) {
      CFStringRef state = report.state(row, j);
      if (!state || !(CFEqual(state, CFSTR("IDLE")) || CFEqual(state, CFSTR("DOWN")) ||
                      CFEqual(state, CFSTR("OFF"))))
        return 0;
    }
    clocks[i].name = CFRetain(name);
    clocks[i].slot = i;
    clocks[i].table = table;
    clocks[i].offset = offset;
    if (maximum < table->mhz[table->count - 1])
      maximum = table->mhz[table->count - 1];
  }
  /* Two tables cannot describe a third, independent CPU tier. */
  if (!has_performance || has_middle == has_efficiency)
    return 0;
  qsort(clocks, core_count, sizeof(*clocks), clock_order);
  for (u32 i = 1; i < core_count; ++i)
    if (CFEqual(clocks[i - 1].name, clocks[i].name))
      return 0;
  frequency_count = core_count;
  frequency_bits = bits_needed(maximum);
  return 1;
}

static void discover_frequencies(void) {
  if (core_count > 65535 || !discover_tables() || !subscribe_cpu_states())
    return;
  CFDictionaryRef sample = report.sample(report.subscription, report.channels, NULL);
  CFArrayRef rows = core_reports(sample);
  if (rows)
    clocks = calloc(core_count, sizeof(*clocks));
  if (!clocks || !map_clocks(rows)) {
    for (u32 i = 0; clocks && i < core_count; ++i)
      if (clocks[i].name)
        CFRelease(clocks[i].name);
    free(clocks);
    clocks = NULL;
    CFRelease(report.channels);
    CFRelease(report.subscription);
  }
  if (sample)
    CFRelease(sample);
}

static void collect_frequencies(void) {
  if (!frequency_count)
    return;
  CFDictionaryRef sample = report.sample(report.subscription, report.channels, NULL);
  CFArrayRef rows = core_reports(sample);
  for (u32 i = 0; rows && i < frequency_count; ++i) {
    struct core_clock *clock = &clocks[i];
    CFDictionaryRef row = CFArrayGetValueAtIndex(rows, clock->slot);
    CFStringRef name = report.name(row);
    if (!name || !CFEqual(name, clock->name) ||
        report.count(row) != clock->offset + (int)clock->table->count) {
      rows = NULL;
      break;
    }
    i64 ticks[MAX_STATES];
    for (u32 j = 0; j < clock->table->count; ++j)
      ticks[j] = report.ticks(row, clock->offset + (int)j);
    u16 mhz = active_mhz(clock->table, clock->previous, ticks, clock_baseline);
    if (mhz) {
      latest.value.small[frequency_index + i] = mhz;
      set_valid(frequency_index + i);
    }
  }
  clock_baseline = rows != NULL;
  if (sample)
    CFRelease(sample);
}
