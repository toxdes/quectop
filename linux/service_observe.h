/* One service's state, memory and CPU time from systemd or OpenRC. */
static char *service_read(long directory, const char *name) {
  if (directory < 0 || clock_ns(1) >= service_deadline)
    return 0;
  long fd = openat(directory, name, RDONLY | NOFOLLOW | 2048, 0);
  char *result = read_proc(fd);
  if (fd >= 0)
    call4(N_close, fd, 0, 0, 0);
  return result;
}

static int service_counter(long directory, const char *name, u64 *value) {
  const char *s = service_read(directory, name);
  if (!s || !number(&s, value))
    return 0;
  while (*s == ' ' || *s == '\n' || *s == '\t')
    ++s;
  return !*s;
}

static int service_path(char *dest, unsigned long capacity, const char *prefix,
                        const char *name, const char *suffix) {
  const char *parts[] = {prefix, name, suffix};
  unsigned long at = 0;
  for (int i = 0; i < 3; ++i)
    for (const char *p = parts[i]; *p; ++p) {
      if (at + 1 == capacity)
        return 0;
      dest[at++] = *p;
    }
  dest[at] = 0;
  return 1;
}

static long service_openrc_group(const char *name, char *path, u32 capacity,
                                 const char **membership, int *legacy) {
  static const char *const prefixes[] = {"/openrc.", "/unified/openrc.", "/openrc/"};
  static const u8 mount_bytes[] = {0, sizeof("/unified") - 1, sizeof("/openrc") - 1};
  for (u32 i = 0; i < 3; ++i) {
    if (clock_ns(1) >= service_deadline)
      return -1;
    if (!service_path(path, capacity, prefixes[i], name, ""))
      return -1;
    long fd = openat(service_cgroups, path + 1, RDONLY | DIRECTORY | NOFOLLOW, 0);
    if (fd >= 0) {
      *membership = path + mount_bytes[i];
      *legacy = i == 2;
      return fd;
    }
  }
  return -1;
}

#include "service_memory.h"

/* cgroup v2 cpu.stat leads with usage_usec, even without the cpu controller. */
static void observe_service_cpu(long group, struct service_observation *row) {
  const char *s = service_read(group, "cpu.stat");
  if (s && prefix(s, "usage_usec ")) {
    s += 11;
    row->cpu_valid = (u8)number(&s, &row->cpu_usec);
  }
}

static void observe_openrc(const char *name, struct service_observation *row) {
  row->flags = SERVICE_IS_OPENRC;
  if (clock_ns(1) >= service_deadline)
    return;
  static const char *const states[] = {"failed/", "stopping/", "starting/",
                                       "inactive/", "started/"};
  static const u8 status[] = {SERVICE_FAILED, SERVICE_STOPPING,
                              SERVICE_ACTIVATING, SERVICE_INACTIVE,
                              SERVICE_ACTIVE};
  char path[300];
  for (u32 i = 0; i < 5; ++i) {
    if (!service_path(path, sizeof(path), states[i], name, ""))
      return;
    if (service_exists(service_openrc, path)) {
      row->flags |= status[i];
      break;
    }
  }
  if (!(row->flags & SERVICE_STATUS_MASK)) {
    if (service_path(path, sizeof(path), "/etc/init.d/", name, "") &&
        service_exists(AT_CWD, path))
      row->flags |= SERVICE_INACTIVE;
  }
  if ((row->flags & SERVICE_STATUS_MASK) == SERVICE_ACTIVE &&
      service_path(path, sizeof(path), "options/", name, "/child_pid")) {
    u64 pid;
    int found = service_counter(service_openrc, path, &pid);
    if (!found && service_path(path, sizeof(path), "daemons/", name, "/001")) {
      const char *line = service_read(service_openrc, path);
      while (line && *line) {
        if (prefix(line, "pidfile=")) {
          line += 8;
          const char *end = line;
          while (*end && *end != '\n')
            ++end;
          unsigned long n = (unsigned long)(end - line);
          if (n && n < sizeof(path) && *line == '/') {
            memcpy(path, line, n);
            path[n] = 0;
            found = service_counter(AT_CWD, path, &pid);
          }
          break;
        }
        while (*line && *line != '\n')
          ++line;
        if (*line)
          ++line;
      }
    }
    if (found && pid && pid <= 0xffffffffU)
      observe_process_uptime((u32)pid, row);
  }
  const char *membership;
  int legacy;
  long group = service_openrc_group(name, path, sizeof(path), &membership, &legacy);
  if (group >= 0) {
    if (service_counter(group, "memory.current", &row->memory) ||
        service_counter(group, "memory.usage_in_bytes", &row->memory))
      row->flags |= SERVICE_HAS_MEMORY;
    observe_service_memory(group, membership, legacy, row);
    observe_service_cpu(group, row);
    call4(N_close, group, 0, 0, 0);
  }
  if (!(row->flags & SERVICE_HAS_MEMORY) &&
      service_path(path, sizeof(path), "memory/openrc_", name,
                   "/memory.usage_in_bytes") &&
      service_counter(service_cgroups, path, &row->memory)) {
    row->flags |= SERVICE_HAS_MEMORY;
  }
}

static void observe_systemd(const char *name, struct service_observation *row) {
  static const char unit_interface[] = "org.freedesktop.systemd1.Unit";
  static const char service_interface[] = "org.freedesktop.systemd1.Service";
  if (service_call("/org/freedesktop/systemd1",
                   "org.freedesktop.systemd1.Manager", "GetUnit", "s", name,
                   0) != 1)
    return;
  char path[800]; /* At most 3 escaped bytes per byte of a 255-byte name. */
  u32 path_bytes;
  const char *unit_path = service_reply_string(service_body, &path_bytes);
  if (!unit_path || path_bytes >= sizeof(path))
    return;
  memcpy(path, unit_path, path_bytes + 1);

  const char *state =
      service_property_string(path, unit_interface, "ActiveState");
  if (state) {
    static const char *const states[] = {
        "",           "inactive",     "active",   "failed",
        "activating", "deactivating", "reloading"};
    row->flags = SERVICE_UNKNOWN;
    for (u32 k = SERVICE_INACTIVE; k <= SERVICE_RELOADING; ++k)
      if (equal(state, states[k]))
        row->flags = (u8)k;
  }
  u64 start;
  if ((row->flags == SERVICE_ACTIVE || row->flags == SERVICE_RELOADING) &&
      service_property_counter(path, unit_interface,
                               "ActiveEnterTimestampMonotonic", &start)) {
    u64 now = clock_ns(1) / 1000;
    if (start && start <= now) {
      row->uptime = (now - start) / 1000000;
      row->flags |= SERVICE_HAS_UPTIME;
    }
  }
  if (service_property_counter(path, service_interface, "MemoryCurrent",
                               &row->memory) &&
      row->memory != ~0ULL)
    row->flags |= SERVICE_HAS_MEMORY;

  const char *group_path =
      service_property_string(path, service_interface, "ControlGroup");
  if (!group_path || group_path[0] != '/' || !group_path[1])
    return;
  long group =
      openat(service_cgroups, group_path + 1, RDONLY | DIRECTORY | NOFOLLOW, 0);
  if (group >= 0) {
    observe_service_memory(group, group_path, 0, row);
    observe_service_cpu(group, row);
    call4(N_close, group, 0, 0, 0);
  }
}
