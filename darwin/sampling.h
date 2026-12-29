#include <mach/mach.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <stddef.h>
#include <sys/sysctl.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include "sensor_values.h"
#include "temperature.h"
#if defined(__arm64__)
#include "frequency.h"
#endif

_Static_assert(CPU_STATE_MAX == 4, "unexpected Mach CPU counters");
static mach_port_t machine;

static void discover_cpus(void) {
  machine = mach_host_self();
  size_t bytes = sizeof(core_count);
  if (sysctlbyname("hw.logicalcpu_max", &core_count, &bytes, NULL, 0) ||
      !core_count || core_count > 1048576)
    fail("cannot determine logical CPU count");
  u64 ram;
  bytes = sizeof(ram);
  if (sysctlbyname("hw.memsize", &ram, &bytes, NULL, 0) || ram < 1024)
    fail("cannot determine physical memory");
  memory_kib = ram / 1024;
}

static void collect_cpu(void) {
  natural_t count;
  processor_info_array_t info;
  mach_msg_type_number_t words;
  if (host_processor_info(machine, PROCESSOR_CPU_LOAD_INFO, &count,
                          &info, &words) != KERN_SUCCESS) {
    memset(cpu_state, 0, core_count);
    return;
  }
  if (count > core_count || words != count * CPU_STATE_MAX)
    fail("CPU topology changed; restart with a new data directory");
  processor_cpu_load_info_t load = (processor_cpu_load_info_t)info;
  u64 total = 0, user = 0, system = 0;
  for (u32 i = 0; i < count; ++i) {
    u32 delta[CPU_STATE_MAX];
    for (u32 j = 0; j < CPU_STATE_MAX; ++j) {
      u32 ticks = load[i].cpu_ticks[j];
      delta[j] = ticks - previous_core[i].ticks[j]; /* 32-bit counter wrap */
      previous_core[i].ticks[j] = ticks;
    }
    if (cpu_state[i]) {
      u64 u = (u64)delta[CPU_STATE_USER] + delta[CPU_STATE_NICE];
      u64 busy = u + delta[CPU_STATE_SYSTEM], elapsed = busy + delta[CPU_STATE_IDLE];
      if (elapsed) {
        latest.value.small[i] = percentage(busy, elapsed);
        set_valid(i);
      }
      user += u;
      system += delta[CPU_STATE_SYSTEM];
      total += elapsed;
    }
    cpu_state[i] = COUNTER_BASELINE;
  }
  vm_deallocate(mach_task_self(), (vm_address_t)info, words * sizeof(*info));
  memset(cpu_state + count, 0, core_count - count);
  if (total) {
    latest.value.small[overall_index] = percentage(user + system, total);
    latest.value.small[user_index] = percentage(user, total);
    latest.value.small[system_index] = percentage(system, total);
    set_valid(overall_index);
    set_valid(user_index);
    set_valid(system_index);
  }
}

static vm_statistics64_data_t vm;
static int vm_valid;
static void collect_memory(void) {
  mach_msg_type_number_t words = HOST_VM_INFO64_COUNT;
  vm_valid = host_statistics64(machine, HOST_VM_INFO64, (host_info64_t)&vm,
                               &words) == KERN_SUCCESS;
  if (vm_valid) {
    /* Anonymous, wired and compressed pages, excluding purgeable memory. */
    u64 pages = (u64)vm.internal_page_count + vm.wire_count + vm.compressor_page_count;
    if (pages >= vm.purgeable_count) {
      u64 used = (pages - vm.purgeable_count) * (vm_page_size / 1024);
      if (used <= memory_kib) {
        latest.value.small[memory_index] = percentage(used, memory_kib);
        set_valid(memory_index);
      }
    }
  }
  struct xsw_usage swap;
  size_t bytes = sizeof(swap);
  if (!sysctlbyname("vm.swapusage", &swap, &bytes, NULL, 0)) {
    swap_kib = swap.xsu_total / 1024;
    if (swap.xsu_total && swap.xsu_used <= swap.xsu_total) {
      latest.value.small[swap_index] = percentage(swap.xsu_used, swap.xsu_total);
      set_valid(swap_index);
    }
  }
}

/* Bytes moved to and from swap files; collect_memory read the counters. */
static void collect_vmstat(u64 elapsed) {
  static u64 previous;
  static int seen;
  u64 swapped = (vm.swapins + vm.swapouts) * vm_page_size;
  if (vm_valid && seen && elapsed && swapped >= previous) {
    latest.value.net[swap_activity_index - small_count] =
        network_rate(swapped, previous, elapsed);
    set_valid(swap_activity_index);
  }
  previous = swapped;
  seen = vm_valid;
}

/* NET_RT_IFLIST2 supplies 64-bit byte counters. Keep one buffer, growing it
 * only when new routes or interfaces no longer fit. */
static u8 *routes;
static size_t route_capacity, route_bytes;
static int read_interfaces(void) {
  int mib[] = {CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0};
  route_bytes = route_capacity;
  if (routes && !sysctl(mib, 6, routes, &route_bytes, NULL, 0))
    return 1;
  if (sysctl(mib, 6, NULL, &route_bytes, NULL, 0) || route_bytes > SIZE_MAX - 4096)
    return 0;
  size_t bytes = route_bytes + 4096;
  void *p = realloc(routes, bytes);
  if (!p)
    return 0;
  routes = p;
  route_bytes = route_capacity = bytes;
  return !sysctl(mib, 6, routes, &route_bytes, NULL, 0);
}
static const struct if_data64 *next_interface(size_t *at, char name[16]) {
  while (route_bytes - *at >= 4) {
    const struct if_msghdr2 *m = (const void *)(routes + *at);
    size_t bytes = m->ifm_msglen;
    if (bytes < 4 || bytes > route_bytes - *at)
      return NULL;
    *at += bytes;
    size_t header = sizeof(*m) + offsetof(struct sockaddr_dl, sdl_data);
    if (m->ifm_type != RTM_IFINFO2 || bytes < header)
      continue;
    const struct sockaddr_dl *addr = (const void *)(m + 1);
    size_t n = addr->sdl_nlen;
    if (addr->sdl_family != AF_LINK || !n || n > 15 || n > bytes - header)
      continue;
    memcpy(name, addr->sdl_data, n);
    name[n] = 0;
    if (interface ? equal(interface, name) : prefix(name, "en"))
      return &m->ifm_data;
  }
  return NULL;
}
/* Kernel enumeration can put idle adapters before en0 and change between
 * boots. The device order is part of the stored history layout. */
static int name_order(const char *a, const char *b) {
  int by_length = (int)strlen(a) - (int)strlen(b);
  return by_length ? by_length : strcmp(a, b);
}
static int interface_order(const void *a, const void *b) {
  return name_order(((const struct net_state *)a)->name, ((const struct net_state *)b)->name);
}
static u32 discover_networks(int populate) {
  if (!populate && !read_interfaces())
    fail("cannot list network interfaces");
  u32 n = 0, bytes = 0;
  char name[16];
  size_t at = 0;
  while (next_interface(&at, name)) {
    if (populate)
      memcpy(networks[n].name, name, strlen(name) + 1);
    bytes += 1 + (u32)strlen(name);
    if (++n > 65535)
      fail("too many network interfaces");
  }
  if (populate && n > 1)
    qsort(networks, n, sizeof(*networks), interface_order);
  interface_count = n;
  return bytes;
}
static void collect_networks(u64 elapsed) {
  if (!interface_count)
    return;
  size_t at = 0;
  char name[16];
  const struct if_data64 *data;
  if (!read_interfaces())
    route_bytes = 0;
  while ((data = next_interface(&at, name))) {
    for (u32 i = 0; i < interface_count; ++i) {
      struct net_state *net = &networks[i];
      if (!equal(name, net->name))
        continue;
      u64 rx = data->ifi_ibytes, tx = data->ifi_obytes;
      if (net->state == COUNTER_BASELINE && elapsed &&
          rx >= net->previous[0] && tx >= net->previous[1]) {
        latest.value.net[2 * i] = network_rate(rx, net->previous[0], elapsed);
        latest.value.net[2 * i + 1] = network_rate(tx, net->previous[1], elapsed);
        set_valid(small_count + 2 * i);
        set_valid(small_count + 2 * i + 1);
      }
      net->previous[0] = rx;
      net->previous[1] = tx;
      net->state = COUNTER_SEEN;
      break;
    }
  }
  for (u32 i = 0; i < interface_count; ++i)
    networks[i].state = networks[i].state == COUNTER_SEEN ? COUNTER_BASELINE : 0;
}

/* Disk I/O of physical disks, from the statistics each IOBlockStorageDriver
 * publishes. Request time runs from submission to completion, as on Linux. */
static int registry_is(io_registry_entry_t entry, CFStringRef key, CFTypeRef expected) {
  CFTypeRef value = IORegistryEntryCreateCFProperty(entry, key, NULL, 0);
  int same = value && CFEqual(value, expected);
  if (value)
    CFRelease(value);
  return same;
}
/* Disk images are backed by a file, like Linux loop devices. */
static int disk_image(io_registry_entry_t driver) {
  CFTypeRef protocol = IORegistryEntrySearchCFProperty(
      driver, kIOServicePlane, CFSTR("Protocol Characteristics"), NULL,
      kIORegistryIterateRecursively | kIORegistryIterateParents);
  CFTypeRef location = NULL;
  if (protocol && CFGetTypeID(protocol) == CFDictionaryGetTypeID())
    location = CFDictionaryGetValue(protocol, CFSTR("Physical Interconnect Location"));
  int image = location && CFEqual(location, CFSTR("File"));
  if (protocol)
    CFRelease(protocol);
  return image;
}
static int tracked_drive(io_registry_entry_t driver, char name[DRIVE_NAME_MAX + 1]) {
  io_registry_entry_t media;
  if (IORegistryEntryGetChildEntry(driver, kIOServicePlane, &media))
    return 0; /* no medium */
  CFTypeRef bsd = IORegistryEntryCreateCFProperty(media, CFSTR("BSD Name"), NULL, 0);
  int tracked = bsd && CFGetTypeID(bsd) == CFStringGetTypeID() &&
                CFStringGetCString(bsd, name, DRIVE_NAME_MAX + 1, kCFStringEncodingASCII);
  if (bsd)
    CFRelease(bsd);
  if (tracked)
    tracked = drive_option ? equal(drive_option, name)
                           : registry_is(media, CFSTR("Removable"), kCFBooleanFalse) &&
                                 registry_is(media, CFSTR("Writable"), kCFBooleanTrue) &&
                                 !disk_image(driver);
  IOObjectRelease(media);
  return tracked;
}
static int drive_order(const void *a, const void *b) {
  return name_order(((const struct drive_state *)a)->name, ((const struct drive_state *)b)->name);
}
static u32 discover_drives(int populate) {
  io_iterator_t iter;
  if (IOServiceGetMatchingServices(0, IOServiceMatching("IOBlockStorageDriver"), &iter))
    return 0;
  u32 n = 0, bytes = 0;
  io_service_t driver;
  while ((driver = IOIteratorNext(iter))) {
    char name[DRIVE_NAME_MAX + 1];
    if (tracked_drive(driver, name)) {
      if (populate && n < drive_count)
        memcpy(drives[n].name, name, strlen(name) + 1);
      bytes += 1 + (u32)strlen(name);
      if (++n > 65535)
        fail("too many drives");
    }
    IOObjectRelease(driver);
  }
  IOObjectRelease(iter);
  if (!populate)
    drive_count = n;
  else if (n != drive_count)
    fail("drive topology changed during startup");
  else if (n > 1)
    qsort(drives, n, sizeof(*drives), drive_order);
  return bytes;
}
static long open_drive(const char *name) {
  io_registry_entry_t driver = 0,
                      media = IOServiceGetMatchingService(0, IOBSDNameMatching(0, 0, name));
  if (media) {
    if (IORegistryEntryGetParentEntry(media, kIOServicePlane, &driver))
      driver = 0;
    IOObjectRelease(media);
  }
  return driver;
}
static u64 drive_statistic(CFDictionaryRef statistics, CFStringRef key) {
  CFNumberRef number = CFDictionaryGetValue(statistics, key);
  i64 value = 0;
  if (number)
    CFNumberGetValue(number, kCFNumberSInt64Type, &value);
  return (u64)value;
}
static void collect_drives(u64 elapsed) {
  for (u32 i = 0; i < drive_count; ++i) {
    struct drive_state *d = &drives[i];
    if (!d->source)
      d->source = open_drive(d->name);
    CFDictionaryRef s = d->source ? IORegistryEntryCreateCFProperty(
        (io_registry_entry_t)d->source, CFSTR("Statistics"), NULL, 0) : NULL;
    if (!s) {
      if (d->source)
        IOObjectRelease((io_registry_entry_t)d->source);
      d->source = 0;
      d->state = 0;
      continue;
    }
    const u64 current[5] = {
        drive_statistic(s, CFSTR("Bytes (Read)")), drive_statistic(s, CFSTR("Bytes (Write)")), 0,
        drive_statistic(s, CFSTR("Operations (Read)")) +
            drive_statistic(s, CFSTR("Operations (Write)")),
        (drive_statistic(s, CFSTR("Total Time (Read)")) +
         drive_statistic(s, CFSTR("Total Time (Write)"))) / 1000000};
    CFRelease(s);
    record_drive(i, current, elapsed);
  }
}
