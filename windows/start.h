/* Process start without a C runtime: seeds the stack guard, then builds a
 * UTF-8 argv and a one-variable environment. */
u64 __stack_chk_guard;
void __stack_chk_fail(void) __attribute__((noreturn));
void __stack_chk_fail(void) { fail("stack smashing detected"); }

/* One event per line. Without a registered source the viewer adds a note. */
static void log_event(const char *text, unsigned long bytes) {
  static char line[512];
  static u32 used;
  for (; bytes; --bytes, ++text) {
    if (*text != '\n') {
      if (used < sizeof(line) - 1)
        line[used++] = *text;
      continue;
    }
    const char *message = line;
    line[used] = 0;
    used = 0;
    HMODULE lib = LoadLibraryExW(L"advapi32.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32);
    __typeof__(&RegisterEventSourceA) open = (void *)GetProcAddress(lib, "RegisterEventSourceA");
    __typeof__(&ReportEventA) write = (void *)GetProcAddress(lib, "ReportEventA");
    __typeof__(&DeregisterEventSource) close =
        (void *)GetProcAddress(lib, "DeregisterEventSource");
    HANDLE log = open && write && close ? open(0, PROGRAM_NAME) : 0;
    if (log) {
      write(log, EVENTLOG_ERROR_TYPE, 0, 0, 0, 1, 0, &message, 0);
      close(log);
    }
  }
}

/* Splits as the Microsoft C runtime does: quotes group words, and backslashes
 * escape only before a quote. Runs in place, so words never outgrow input. */
static int split_arguments(char *p, char **argv) {
  int argc = 0;
  for (;;) {
    while (*p == ' ' || *p == '\t')
      ++p;
    if (!*p)
      return argc;
    char *out = p;
    int quoted = 0, program = !argc;
    argv[argc++] = out;
    for (; *p && (quoted || (*p != ' ' && *p != '\t')); ++p) {
      u32 slashes = 0;
      while (!program && p[slashes] == '\\')
        ++slashes;
      if (slashes && p[slashes] == '"') {
        for (u32 i = 0; i < slashes / 2; ++i)
          *out++ = '\\';
        p += slashes;
        if (slashes % 2) {
          *out++ = '"';
          continue;
        }
      }
      if (*p != '"')
        *out++ = *p;
      else if (!program && quoted && p[1] == '"')
        *out++ = *p++;
      else
        quoted = !quoted;
    }
    int last = !*p;
    *out = 0;
    if (last)
      return argc;
    ++p;
  }
}

void entry(void) __attribute__((noreturn, no_stack_protector));
void entry(void) {
  /* As the C runtime does; the loader already randomized both addresses. */
  __stack_chk_guard = (clock_ns(7) * 0x9e3779b97f4a7c15ULL ^ clock_ns(0) ^
                       (u64)&__stack_chk_guard ^ (u64)__builtin_frame_address(0) << 16) &
                      ~255ULL;
  static char home[sizeof("HOME=") + 3 * MAX_PATH] = "HOME=";
  static char *env[2] = {home};
  WCHAR local[MAX_PATH];
  ULONG used;
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
  if (n && n < MAX_PATH)
    RtlUnicodeToUTF8N(home + sizeof("HOME=") - 1, 3 * MAX_PATH, &used, local,
                      n * sizeof(WCHAR));
  const WCHAR *line = GetCommandLineW();
  u32 units = 0;
  while (line[units])
    ++units;
  /* At most one argument per two characters, then three bytes for each. */
  unsigned long slots = units / 2 + 2;
  char **argv = map_memory(slots * sizeof(*argv) + 3 * units + 1);
  if (!argv)
    fail("cannot allocate arguments");
  char *text = (char *)(argv + slots);
  RtlUnicodeToUTF8N(text, 3 * units, &used, line, units * sizeof(WCHAR));
  cli(split_arguments(text, argv), argv, env);
}
