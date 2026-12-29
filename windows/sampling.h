/* Windows collectors. One system call reads each group of up to 64 CPUs, one
 * reads memory and one the page files, all through the input scratch. */
NTSTATUS NTAPI NtQuerySystemInformationEx(int, const void *, ULONG, void *, ULONG, ULONG *);

static u16 group_count;
static void discover_cpus(void) {
  core_count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  group_count = GetActiveProcessorGroupCount();
  MEMORYSTATUSEX memory = {.dwLength = sizeof(memory)};
  if (!core_count || !GlobalMemoryStatusEx(&memory))
    fail("cannot determine CPU count and physical memory");
  memory_kib = memory.ullTotalPhys / 1024;
}
static void collect_cpu(void) {
  /* One processor group. Windows refuses a size that is not a multiple. */
  enum { ROOM = sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) * 64 };
  _Static_assert(sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) == 48, "kernel layout");
  _Static_assert(ROOM <= sizeof(input), "one processor group fits the scratch");
  u64 total = 0, user = 0, system = 0;
  u32 cpu = 0;
  for (u16 group = 0; group < group_count; ++group) {
    ULONG bytes;
    if ((group_count == 1
             ? NtQuerySystemInformation(SystemProcessorPerformanceInformation, input,
                                        ROOM, &bytes)
             : NtQuerySystemInformationEx(SystemProcessorPerformanceInformation, &group,
                                          sizeof(group), input, ROOM, &bytes)) < 0)
      break;
    const SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION *p = (const void *)input;
    for (u32 n = bytes / sizeof(*p); n; --n, ++p, ++cpu) {
      if (cpu == core_count)
        fail("CPU topology changed; restart with a new data directory");
      struct cpu_counters now = {(u64)p->IdleTime.QuadPart, (u64)p->KernelTime.QuadPart,
                                 (u64)p->UserTime.QuadPart},
                          *old = &previous_core[cpu];
      if (cpu_state[cpu] && now.idle >= old->idle && now.kernel >= old->kernel &&
          now.user >= old->user) {
        /* Kernel time counts idle time as well. */
        u64 u = now.user - old->user, idle = now.idle - old->idle,
            elapsed = now.kernel - old->kernel + u;
        if (elapsed && idle + u <= elapsed) {
          latest.value.small[cpu] = percentage(elapsed - idle, elapsed);
          set_valid(cpu);
          total += elapsed;
          user += u;
          system += elapsed - idle - u;
        }
      }
      *old = now;
      cpu_state[cpu] = COUNTER_BASELINE;
    }
  }
  memset(cpu_state + cpu, 0, core_count - cpu);
  if (total) {
    latest.value.small[overall_index] = percentage(user + system, total);
    latest.value.small[user_index] = percentage(user, total);
    latest.value.small[system_index] = percentage(system, total);
    set_valid(overall_index);
    set_valid(user_index);
    set_valid(system_index);
  }
}

static void collect_memory(void) {
  ULONG bytes;
  /* SYSTEM_PERFORMANCE_INFORMATION: AvailablePages, as Task Manager reads. */
  if (NtQuerySystemInformation(SystemPerformanceInformation, input, sizeof(input),
                               &bytes) >= 0) {
    u64 available = (u64)load_le32((const u8 *)input + 44) * 4;
    if (available <= memory_kib) {
      latest.value.small[memory_index] = percentage(memory_kib - available, memory_kib);
      set_valid(memory_index);
    }
  }
  /* SystemPageFileInformation: next offset, size and use in pages. */
  if (NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)18, input, sizeof(input),
                               &bytes) >= 0) {
    u64 pages = 0, used = 0;
    const u8 *p = (const u8 *)input;
    for (u32 next = bytes ? 1 : 0; next; p += next) {
      next = load_le32(p);
      pages += load_le32(p + 4);
      used += load_le32(p + 8);
    }
    swap_kib = pages * 4;
    if (pages && used <= pages) {
      latest.value.small[swap_index] = percentage(used, pages);
      set_valid(swap_index);
    }
  }
}

/* Clock speeds come from the kernel's Processor Information counters: nominal
 * MHz times % Processor Performance, the ratio Task Manager shows. The PerfLib
 * calls and fixed counter IDs follow Microsoft's sample, "Using the PerfLib
 * Functions to Consume Counter Data". PDH would add several DLLs. */
struct frequency {
  u64 work, previous_work;
  u32 base, previous_base, nominal;
};
struct perf_query {
  GUID set;
  u32 status, bytes, counter, instance, index, reserved;
  WCHAR name[4];
};
enum { PERF_NOMINAL_MHZ = 17, PERF_PERFORMANCE = 24, PERF_PERFORMANCE_BASE = 25 };
static struct frequency *frequencies;
static void *clock_query;
static u8 *clock_data;
static u32 clock_room;
static ULONG(WINAPI *perf_open)(const WCHAR *, HANDLE *);
static ULONG(WINAPI *perf_add)(HANDLE, struct perf_query *, ULONG);
static ULONG(WINAPI *perf_read)(HANDLE, void *, ULONG, ULONG *);
static ULONG(WINAPI *perf_close)(HANDLE);

static void add_counter(void *query, u32 counter) {
  struct perf_query q = {
      {0xb4fc721a, 0x0378, 0x476f, {0x89, 0xba, 0xa5, 0xa7, 0x9f, 0x81, 0x0b, 0x36}},
      0, sizeof(q), counter, 0xffffffff, 0, 0, L"*"};
  perf_add(query, &q, sizeof(q));
}
/* Stores each CPU's values and returns the CPU count. Totals are skipped. The
 * value size tells the 64-bit work counter from its 32-bit base. */
static u32 read_clocks(void *query, int nominal) {
  ULONG bytes;
  u32 cpus = 0;
  if (perf_read(query, clock_data, clock_room, &bytes) || bytes < 48)
    return 0;
  const u8 *p = clock_data + 48, *end = clock_data + bytes; /* PERF_DATA_HEADER */
  for (u32 sets = load_le32(clock_data + 4); sets && end - p >= 24; --sets) {
    const u8 *next = p + load_le32(p + 8), *q = p + 24;
    u32 left = load_le32(p + 4) == 4 ? load_le32(p + 20) : 0; /* MULTIPLE_INSTANCES */
    for (cpus = 0; left && end - q >= 28; --left) {
      const WCHAR *name = (const void *)(q + 8);
      while (*name && *name != '_')
        ++name;
      q += load_le32(q);
      if (!*name) {
        if (frequencies && cpus < frequency_count) {
          struct frequency *f = &frequencies[cpus];
          u32 low = load_le32(q + 8);
          if (nominal)
            f->nominal = low;
          else if (load_le32(q) == 8)
            f->work = low | (u64)load_le32(q + 12) << 32;
          else
            f->base = low;
        }
        ++cpus;
      }
      q += load_le32(q + 4);
    }
    p = next;
  }
  return cpus;
}
static u32 read_nominal_clocks(void) {
  HANDLE query;
  if (perf_open(0, &query))
    return 0;
  add_counter(query, PERF_NOMINAL_MHZ);
  u32 cpus = read_clocks(query, 1);
  perf_close(query);
  return cpus;
}
static void discover_frequencies(void) {
  HMODULE lib = GetModuleHandleW(L"kernelbase.dll");
  for (u32 i = 0; i < 2 && !perf_open; ++i) {
    if (i)
      lib = LoadLibraryExW(L"advapi32.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32);
    perf_open = (void *)GetProcAddress(lib, "PerfOpenQueryHandle");
    perf_add = (void *)GetProcAddress(lib, "PerfAddCounters");
    perf_read = (void *)GetProcAddress(lib, "PerfQueryCounterData");
    perf_close = (void *)GetProcAddress(lib, "PerfCloseQueryHandle");
  }
  HANDLE query;
  ULONG bytes = 0;
  if (!perf_open || !perf_add || !perf_read || !perf_close || perf_open(0, &query))
    return;
  add_counter(query, PERF_PERFORMANCE);
  add_counter(query, PERF_PERFORMANCE_BASE);
  perf_read(query, 0, 0, &bytes); /* only measures */
  clock_room = sizeof(input);
  clock_data = (u8 *)input;
  if (bytes > sizeof(input)) {
    clock_room = bytes;
    clock_data = map_memory(bytes);
  }
  if (!clock_data || read_nominal_clocks() != core_count) {
    perf_close(query);
    return;
  }
  clock_query = query;
  frequency_count = core_count;
  /* Windows does not report the turbo limit, so leave room to 8191 MHz. */
  frequency_bits = 13;
}
static void collect_frequencies(void) {
  if (!frequency_count || read_clocks(clock_query, 0) != frequency_count)
    return;
  for (u32 i = 0; i < frequency_count; ++i) {
    struct frequency *f = &frequencies[i];
    u64 work = f->work - f->previous_work;
    u32 base = f->base - f->previous_base; /* no change: the core stayed idle */
    if (f->previous_work && f->work > f->previous_work && base) {
      u64 scale = base * 100ULL, mhz = (work * f->nominal + scale / 2) / scale;
      if (mhz && mhz < 1U << 13) {
        latest.value.small[frequency_index + i] = (u16)mhz;
        set_valid(frequency_index + i);
      }
    }
    f->previous_work = f->work;
    f->previous_base = f->base;
  }
}

/* Default: adapters with a physical connector, which skips filters, tunnels,
 * virtual switches and loopback. */
static u32 interface_name(const MIB_IF_ROW2 *row, char name[16]) {
  u32 n = to_utf8(name, 15, row->Alias, wide_length(row->Alias));
  name[n] = 0;
  if (interface) {
    u32 i = 0;
    while (i < n && interface[i] == name[i])
      ++i;
    return i == n && (n > 12 || !interface[n]) ? n : 0; /* long names are cut */
  }
  return row->InterfaceAndOperStatusFlags.HardwareInterface &&
                 row->InterfaceAndOperStatusFlags.ConnectorPresent &&
                 !row->InterfaceAndOperStatusFlags.FilterInterface
             ? n
             : 0;
}
static u32 discover_networks(int populate) {
  MIB_IF_TABLE2 *table;
  if (GetIfTable2(&table))
    fail("cannot list network interfaces");
  u32 n = 0, bytes = 0;
  for (u32 i = 0; i < table->NumEntries; ++i) {
    const MIB_IF_ROW2 *row = &table->Table[i];
    char name[16];
    u32 size = interface_name(row, name);
    if (!size)
      continue;
    if (populate && n < interface_count) {
      /* LUIDs start with the interface type and survive restarts, so this
       * order is stable: Ethernet, then Wi-Fi, then mobile broadband. */
      u32 at = n;
      while (at && networks[at - 1].luid > row->InterfaceLuid.Value) {
        networks[at] = networks[at - 1];
        --at;
      }
      networks[at] = (struct net_state){.luid = row->InterfaceLuid.Value};
      memcpy(networks[at].name, name, size + 1);
    }
    bytes += 1 + size;
    if (++n > 65535)
      fail("too many network interfaces");
  }
  FreeMibTable(table);
  if (populate && n != interface_count)
    fail("network topology changed during startup");
  interface_count = n;
  return bytes;
}
/* Asks for each tracked adapter; the full table has a 1352-byte row for every
 * filter and tunnel as well. */
static void collect_networks(u64 elapsed) {
  _Static_assert(sizeof(MIB_IF_ROW2) <= sizeof(input), "interface row fits the scratch");
  MIB_IF_ROW2 *row = (MIB_IF_ROW2 *)input;
  for (u32 i = 0; i < interface_count; ++i) {
    struct net_state *net = &networks[i];
    row->InterfaceLuid.Value = net->luid;
    row->InterfaceIndex = 0;
    if (GetIfEntry2(row)) {
      net->state = 0;
      continue;
    }
    if (net->state && elapsed && row->InOctets >= net->previous[0] &&
        row->OutOctets >= net->previous[1]) {
      latest.value.net[2 * i] = network_rate(row->InOctets, net->previous[0], elapsed);
      latest.value.net[2 * i + 1] = network_rate(row->OutOctets, net->previous[1], elapsed);
      set_valid(small_count + 2 * i);
      set_valid(small_count + 2 * i + 1);
    }
    net->previous[0] = row->InOctets;
    net->previous[1] = row->OutOctets;
    net->state = COUNTER_BASELINE;
  }
}

/* Disk I/O of physical disks, named as in Task Manager and without spaces:
 * disk0 is \\.\PhysicalDrive0. These requests need no access rights. */
static long drive_request(long fd, u32 code, const void *query, u32 bytes) {
  IO_STATUS_BLOCK io;
  return nt_result(NtDeviceIoControlFile(NT_HANDLE(fd), 0, 0, 0, &io, code, (void *)query,
                                         bytes, input, sizeof(input)));
}
static long open_drive(const char *name) {
  char path[32] = "\\\\.\\PhysicalDrive";
  memcpy(path + 17, name + 4, length(name + 4) + 1);
  return open_file(AT_CWD, path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, 0);
}
/* Default: disks without removable media, except mounted disk images. */
static u32 discover_drives(int populate) {
  static const u32 query[3] = {StorageDeviceProperty, PropertyStandardQuery};
  const STORAGE_DEVICE_DESCRIPTOR *device = (const void *)input;
  u32 n = 0, bytes = 0;
  for (u32 i = 0; i < 64; ++i) {
    char name[8] = "disk";
    *decimal(name + 4, i) = 0;
    long fd = !drive_option || equal(drive_option, name) ? open_drive(name) : -1;
    if (fd < 0)
      continue;
    int tracked = drive_option ||
                  (!drive_request(fd, IOCTL_STORAGE_QUERY_PROPERTY, query, sizeof(query)) &&
                   !device->RemovableMedia && device->BusType != BusTypeFileBackedVirtual);
    close_file(fd);
    if (!tracked)
      continue;
    if (populate && n < drive_count)
      memcpy(drives[n].name, name, sizeof(name));
    bytes += 1 + length(name);
    ++n;
  }
  if (populate && n != drive_count)
    fail("drive topology changed during startup");
  drive_count = n;
  return bytes;
}
static void collect_drives(u64 elapsed) {
  const DISK_PERFORMANCE *p = (const void *)input;
  for (u32 i = 0; i < drive_count; ++i) {
    struct drive_state *d = &drives[i];
    if (!d->source)
      d->source = open_drive(d->name);
    if (d->source < 0 || drive_request(d->source, IOCTL_DISK_PERFORMANCE, 0, 0)) {
      if (d->source > 0)
        close_file(d->source);
      d->source = 0;
      d->state = 0;
      continue;
    }
    /* Times are in 100 ns. Whatever is not idle time is busy. */
    const u64 current[5] = {
        (u64)p->BytesRead.QuadPart, (u64)p->BytesWritten.QuadPart,
        (u64)(p->QueryTime.QuadPart - p->IdleTime.QuadPart) / 10000,
        (u64)p->ReadCount + p->WriteCount,
        (u64)(p->ReadTime.QuadPart + p->WriteTime.QuadPart) / 10000};
    record_drive(i, current, elapsed);
  }
}
