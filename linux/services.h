static int service_exists(long directory, const char *name) {
  if (clock_ns(1) >= service_deadline)
    return 0;
  long fd = openat(directory, name, PATH_ONLY | NOFOLLOW, 0);
  if (fd < 0)
    return 0;
  call4(N_close, fd, 0, 0, 0);
  return 1;
}

static void service_detect(char **env) {
  long fd = openat(AT_CWD, "/run/systemd/system", RDONLY | DIRECTORY, 0);
  if (fd >= 0) {
    service_backend = SERVICE_SYSTEMD;
    call4(N_close, fd, 0, 0, 0);
  } else {
    service_openrc = openat(AT_CWD, "/run/openrc", RDONLY | DIRECTORY, 0);
    if (service_openrc >= 0)
      service_backend = SERVICE_OPENRC;
  }
  service_proc = openat(AT_CWD, "/proc", RDONLY | DIRECTORY, 0);
  service_cgroups = openat(AT_CWD, "/sys/fs/cgroup", RDONLY | DIRECTORY, 0);
  while (*env)
    ++env;
  for (unsigned long *aux = (unsigned long *)(env + 1); aux[0]; aux += 2)
    if (aux[0] == 17) /* AT_CLKTCK, independent of kernel CONFIG_HZ. */
      service_clock_ticks = aux[1];
}

static int service_hex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}
static u32 service_name_size(const char *s, u32 n) {
  if (!n)
    fail("--services contains an empty name");
  for (u32 i = 0; i < n; ++i) {
    char c = s[i];
    if (c == '\\') {
      if (i + 3 >= n || s[i + 1] != 'x' || !service_hex(s[i + 2]) ||
          !service_hex(s[i + 3]))
        fail("invalid escape in service name");
      i += 3;
    } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == ':' || c == '_' || c == '.' ||
                 c == '@' || c == '-'))
      fail("invalid character in service name");
  }
  u32 bytes = n;
  static const char suffix[] = ".service";
  int match = n >= 8;
  for (u32 i = 0; match && i < 8; ++i)
    match = s[n - 8 + i] == suffix[i];
  if (!match && service_backend == SERVICE_SYSTEMD)
    bytes += 8;
  if (bytes > 255)
    fail("service name exceeds 255 bytes including .service");
  return bytes;
}
/* D-Bus replies borrow input after proc and mount parsing finish. */
#include "service_dbus.h"
