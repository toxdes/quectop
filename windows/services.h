/* Service control manager queries. sechost.dll loads only for --services. */
static __typeof__(&OpenSCManagerW) open_manager;
static __typeof__(&OpenServiceW) open_service;
static __typeof__(&QueryServiceStatusEx) query_service;
static __typeof__(&CloseServiceHandle) close_service;
static SC_HANDLE service_manager;

static void service_detect(char **env) {
  (void)env;
  HMODULE lib = LoadLibraryExW(L"sechost.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32);
  open_manager = (void *)GetProcAddress(lib, "OpenSCManagerW");
  open_service = (void *)GetProcAddress(lib, "OpenServiceW");
  query_service = (void *)GetProcAddress(lib, "QueryServiceStatusEx");
  close_service = (void *)GetProcAddress(lib, "CloseServiceHandle");
  if (open_manager && open_service && query_service && close_service)
    service_manager = open_manager(0, 0, SC_MANAGER_CONNECT);
}
static u32 service_name_size(const char *s, u32 n) {
  if (!n || n > 255)
    fail("--services expects service names of 1 to 255 bytes");
  for (u32 i = 0; i < n; ++i)
    if ((u8)s[i] < ' ' || s[i] == '/' || s[i] == '\\')
      fail("invalid character in service name");
  return n;
}

/* SYSTEM_PROCESS_INFORMATION; each entry's threads follow it. */
struct process_entry {
  u32 next, threads;
  u64 private_resident;
  u32 faults, peak_threads;
  u64 cycles, born, user, kernel; /* times in 100 ns */
  UNICODE_STRING image;
  u64 priority, pid, parent;
  u32 handles, session;
  u64 key, peak_virtual, virtual, page_faults, peak_resident, resident;
};
_Static_assert(__builtin_offsetof(struct process_entry, resident) == 144, "kernel layout");
static struct process_entry *processes;

/* One list serves every service of a snapshot, and needs no access to the
 * processes themselves. */
static void list_processes(void) {
  static ULONG room;
  for (u32 tries = 0; tries < 3; ++tries) {
    ULONG needed = 0;
    void *p = room ? map_memory(room) : 0;
    if (NtQuerySystemInformation(SystemProcessInformation, p, p ? room : 0, &needed) >= 0 && p) {
      processes = p;
      return;
    }
    if (p)
      unmap_memory(p, room);
    room = needed + 65536;
  }
}
static void release_processes(void) {
  if (processes)
    unmap_memory(processes, 0);
  processes = 0;
}
/* Sums the service's process and its descendants, as a cgroup does on Linux.
 * The list runs from the oldest process, so parents precede their children
 * and a reused parent ID never matches. */
static void observe_processes(u32 pid, struct service_observation *row) {
  u32 *members = (u32 *)input, n = 0;
  u64 cpu = 0, resident = 0, private_resident = 0, now = SHARED_U64(0x14);
  if (!processes)
    list_processes();
  for (const struct process_entry *p = processes; p;
       p = p->next ? (const void *)((const u8 *)p + p->next) : 0) {
    int member = !n && p->pid == pid;
    for (u32 i = 0; i < n && !member; ++i)
      member = members[i] == p->parent;
    if (!member)
      continue;
    if (n == 256) /* as on Linux */
      return;
    if (!n && p->born <= now) {
      row->uptime = (now - p->born) / 10000000;
      row->flags |= SERVICE_HAS_UPTIME | SERVICE_PROCESS_AGE;
    }
    members[n++] = (u32)p->pid;
    cpu += p->user + p->kernel;
    resident += p->resident;
    private_resident += p->private_resident;
  }
  if (!n)
    return;
  row->mapped[SERVICE_RSS] = resident / 1024;
  row->mapped[SERVICE_USS] = private_resident / 1024;
  row->mapped_valid = 1 << SERVICE_RSS | 1 << SERVICE_USS;
  row->cpu_usec = cpu / 10;
  row->cpu_valid = 1;
}
/* Opened by name each time: a kept handle would block the service's removal. */
static void observe_windows_service(const char *name, struct service_observation *row) {
  static const u8 states[] = {
      SERVICE_UNAVAILABLE, SERVICE_INACTIVE, SERVICE_ACTIVATING, SERVICE_STOPPING,
      SERVICE_ACTIVE,      SERVICE_ACTIVATING, SERVICE_UNKNOWN,  SERVICE_UNKNOWN};
  WCHAR wide[256];
  ULONG used;
  if (!service_manager ||
      RtlUTF8ToUnicodeN(wide, sizeof(wide) - sizeof(WCHAR), &used, name, length(name)) < 0)
    return;
  wide[used / sizeof(WCHAR)] = 0;
  SC_HANDLE service = open_service(service_manager, wide, SERVICE_QUERY_STATUS);
  if (!service)
    return;
  SERVICE_STATUS_PROCESS status;
  DWORD bytes;
  int known = query_service(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status,
                            sizeof(status), &bytes);
  close_service(service);
  if (!known)
    return;
  row->flags = states[status.dwCurrentState & 7];
  if (row->flags == SERVICE_INACTIVE && status.dwWin32ExitCode &&
      status.dwWin32ExitCode != ERROR_SERVICE_NEVER_STARTED)
    row->flags = SERVICE_FAILED;
  if (row->flags == SERVICE_ACTIVE && status.dwProcessId)
    observe_processes(status.dwProcessId, row);
}
