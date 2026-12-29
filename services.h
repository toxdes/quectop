/* Optional service snapshots share one cooperative 100 ms deadline. */
enum service_status {
  SERVICE_UNAVAILABLE = 0,
  SERVICE_INACTIVE = 1,
  SERVICE_ACTIVE = 2,
  SERVICE_FAILED = 3,
  SERVICE_ACTIVATING = 4,
  SERVICE_STOPPING = 5,
  SERVICE_RELOADING = 6,
  SERVICE_UNKNOWN = 7
};
enum service_flag {
  SERVICE_STATUS_MASK = 7,
  SERVICE_HAS_MEMORY = 8,
  SERVICE_HAS_UPTIME = 16,
  SERVICE_HAS_DETAIL = 32,
  SERVICE_IS_OPENRC = 64,
  SERVICE_PROCESS_AGE = 128
};
enum service_metric {
  SERVICE_RSS,
  SERVICE_PSS,
  SERVICE_USS,
  SERVICE_ANON,
  SERVICE_FILE,
  SERVICE_SHMEM,
  SERVICE_MAPPED_COUNT
};
#define SERVICE_MAPPED_ALL ((1U << SERVICE_MAPPED_COUNT) - 1)
#define SERVICE_DETAIL_CPU 64 /* detail mask bit after the mapped figures */
/* Flags, four u64 varints, detail mask, CPU varint and four 17-bit values. */
#define SERVICE_ENTRY_OVERHEAD (1 + 4 * 10 + 1 + 10 + (4 * 17 + 7) / 8)
#ifdef __linux__
enum service_backend { SERVICE_NONE, SERVICE_SYSTEMD, SERVICE_OPENRC };
static enum service_backend service_backend;
#endif
static const char *services_option;
static char **service_names, *service_strings;
static u32 service_count, service_string_bytes;
#ifdef __linux__
static long service_openrc = -1, service_proc = -1, service_cgroups = -1;
static unsigned long service_clock_ticks;
#endif
static u32 service_first;
static u64 service_deadline;

struct service_observation {
  u64 memory, uptime, cpu_usec; /* cpu_usec: CPU time used when cpu_valid */
  u64 mapped[SERVICE_MAPPED_COUNT]; /* KiB, indexed by service_metric. */
  u8 mapped_valid;
  u8 flags, cpu_valid;
};
/* Previous CPU usage per service; at_us is 0 without a baseline. */
struct service_cpu {
  u64 usage_usec, at_us;
};
static struct service_cpu *service_cpu;

#ifdef __APPLE__
#include "darwin/services.h"
#elif defined(_WIN32)
#include "windows/services.h"
#else
#include "linux/services.h"
#endif
/* Length of one --services entry, up to the next comma. */
static inline __attribute__((always_inline)) u32
service_token(const char *s) {
  u32 n = 0;
  while (s[n] && s[n] != ',')
    ++n;
  return n;
}
static void measure_services(char **env) {
  if (!services_option)
    return;
  service_detect(env);
  const char *s = services_option;
  for (;;) {
    u32 n = service_token(s);
    service_string_bytes += service_name_size(s, n) + 1;
    if (++service_count > 65535)
      fail("too many services");
    if (!s[n])
      break;
    s += n + 1;
  }
}
static void initialize_services(void) {
  if (!services_option)
    return;
  const char *s = services_option;
  char *out = service_strings;
  service_count = 0;
  for (;;) {
    u32 n = service_token(s);
    u32 size = service_name_size(s, n);
    memcpy(out, s, n);
#ifdef __linux__
    if (size > n)
      memcpy(out + n, ".service", 8);
#endif
    out[size] = 0;
    u32 i = 0;
    while (i < service_count && !equal(service_names[i], out))
      ++i;
    if (i == service_count) {
      service_names[service_count++] = out;
      out += size + 1;
    }
    if (!s[n])
      break;
    s += n + 1;
  }
}

static u32 service_varint(u8 *dest, u32 at, u64 value) {
  do {
    u8 byte = (u8)(value & 127);
    value >>= 7;
    dest[at++] = byte | (value ? 128 : 0);
  } while (value);
  return at;
}
#ifdef __linux__
#include "linux/service_observe.h"
#endif
#ifndef __APPLE__
/* Absolute KiB value with four significant digits: mantissa(14), one
 * optional decimal digit, binary unit(2) for KiB/MiB/GiB/TiB. */
static u32 service_pack(u64 kib) {
  u64 factor = 1;
  u32 unit = 0;
  while (unit < 3 && kib / factor >= 10000) {
    factor *= 1024;
    ++unit;
  }
  for (;;) {
    u64 integer = kib / factor, scaled = kib * 10;
    u32 decimals = integer <= 999 ? 1 : 0;
    u64 mantissa = decimals ? scaled / factor + (scaled % factor * 2 >= factor)
                            : integer + ((kib % factor) * 2 >= factor);
    if (mantissa <= 9999)
      return (mantissa << 3) | ((u32)decimals << 2) | unit;
    if (decimals) {
      mantissa = integer + ((kib % factor) * 2 >= factor);
      if (mantissa <= 9999)
        return (mantissa << 3) | unit;
    }
    if (unit == 3)
      fail("service memory exceeds packed format limit");
    factor *= 1024;
    ++unit;
  }
}
#endif
/* cpu is in 0.1% steps of one CPU, used only with SERVICE_DETAIL_CPU. */
static u32 encode_service(u8 *dest, const char *name,
                          struct service_observation *row, int has_cpu,
                          u64 cpu) {
  u32 n = (u32)length(name), at = 0;
  u8 mask = row->mapped_valid;
#ifdef __linux__
  for (u32 i = SERVICE_USS; i < SERVICE_MAPPED_COUNT; ++i)
    if (!(mask & (1U << SERVICE_PSS)) ||
        row->mapped[i] > row->mapped[SERVICE_PSS])
      mask &= (u8) ~(1 << i);
#endif
  if (has_cpu)
    mask |= SERVICE_DETAIL_CPU;
  dest[at++] = (u8)n;
  dest[at++] = row->flags | (mask ? SERVICE_HAS_DETAIL : 0);
  memcpy(dest + at, name, n);
  at += n;
#ifdef __linux__
  if (row->flags & SERVICE_HAS_MEMORY)
    at = service_varint(dest, at, row->memory);
#endif
  if (row->flags & SERVICE_HAS_UPTIME)
    at = service_varint(dest, at, row->uptime);
  if (mask) {
    dest[at++] = mask;
    if (has_cpu)
      at = service_varint(dest, at, cpu);
#ifdef __APPLE__
    at = service_varint(dest, at, row->mapped[SERVICE_RSS]);
#else
    for (u32 i = SERVICE_RSS; i <= SERVICE_PSS; ++i)
      if (mask & (1 << i))
        at = service_varint(dest, at, row->mapped[i]);
    u32 bit = 0;
    /* Up to four 17-bit packed values; put() ORs into zeroed bytes. */
    memset(dest + at, 0, 9);
    for (u32 i = SERVICE_USS; i < SERVICE_MAPPED_COUNT; ++i)
      if (mask & (1 << i))
        put(dest + at, &bit, service_pack(row->mapped[i]), 17);
    at += (bit + 7) / 8;
#endif
  }
  return at;
}

static u32 encode_services(u8 *dest) {
  if (!service_count)
    return 0;
  service_deadline = clock_ns(1) + 100000000ULL;
#ifdef __linux__
  if (service_backend == SERVICE_SYSTEMD)
    service_connect();
#endif
  u32 at = 0;
  for (u32 i = 0; i < service_count; ++i) {
    u32 index = (service_first + i) % service_count;
    const char *name = service_names[index];
    struct service_observation row = {0};
#ifdef __APPLE__
    if (clock_ns(1) < service_deadline)
      observe_launchd(name, &row);
#elif defined(_WIN32)
    if (clock_ns(1) < service_deadline)
      observe_windows_service(name, &row);
#else
    row.flags = service_backend == SERVICE_OPENRC ? SERVICE_IS_OPENRC : 0;
    if (clock_ns(1) < service_deadline) {
      if (service_backend == SERVICE_SYSTEMD)
        observe_systemd(name, &row);
      else if (service_backend == SERVICE_OPENRC)
        observe_openrc(name, &row);
    }
#endif
    /* Average use since this service's previous reading. */
    struct service_cpu *c = &service_cpu[index];
    u64 now = clock_ns(1) / 1000, cpu = 0;
    int has_cpu = 0;
    if (row.cpu_valid && c->at_us && now > c->at_us &&
        row.cpu_usec >= c->usage_usec) {
      cpu = (row.cpu_usec - c->usage_usec) * 1000 / (now - c->at_us);
      has_cpu = 1;
    }
    c->usage_usec = row.cpu_usec;
    c->at_us = row.cpu_valid ? now : 0;
    at += encode_service(dest + at, name, &row, has_cpu, cpu);
  }
#ifdef _WIN32
  release_processes();
#endif
  service_first = (service_first + 1) % service_count;
  return at;
}
