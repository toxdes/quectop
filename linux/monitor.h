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
