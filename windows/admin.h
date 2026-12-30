/* Windows side of the management commands. */
#define ROOT "administrator rights"
#define HOME_ROOT "HOME="
#define SYSTEM_DIR system_path(system_directory, "")
#define USER_PARENT PROGRAM_NAME
#define USER_DIR "managed"
#if HUB_CLI
#define STATE_DIR system_path(state_directory, "\\site")
#define USER_STATE "\\" PROGRAM_NAME "\\managed\\site"
#else
#define STATE_DIR system_path(state_directory, "\\data")
#define USER_STATE "\\" PROGRAM_NAME "\\managed\\data"
#endif
#define USER_NOTE "It starts when you sign in.\n"
#define CLOEXEC 0 /* handles are never inherited */
#define release_fd(fd) ((void)close_file(fd))
#define disable_dumps() 0
#define set_group(fd, group) 0
#define sync_directory(fd) 0 /* NTFS journals names */
#define find_file(dir, name) file_exists(dir, name)
#define check_descriptors() ((void)0)
/* A function from a library that only these commands need. */
#define IMPORT(library, name) ((__typeof__(&name))import_function(library, #name))

static void *import_function(const WCHAR *library, const char *name) {
  void *f = (void *)GetProcAddress(
      LoadLibraryExW(library, 0, LOAD_LIBRARY_SEARCH_SYSTEM32), name);
  if (!f)
    fail("cannot load a system library");
  return f;
}

static char system_directory[64], state_directory[64];
/* ProgramData on the system drive; never trust the caller's environment. */
static const char *system_path(char *out, const char *suffix) {
  struct buffer b = {out, 0, sizeof(system_directory)};
  char drive = *(const volatile char *)0x7ffe0030; /* NtSystemRoot */
  push(&b, &drive, 1);
  putstr(&b, ":\\ProgramData\\" PROGRAM_NAME "-managed");
  putstr(&b, suffix);
  return out;
}
static struct attrs attributes(long fd) {
  struct access a = access_of(fd);
  return (struct attrs){a.owner, SERVICE_ID, a.mode, file_facts(fd).NumberOfLinks};
}
static int service_group(u32 gid) { return gid == SERVICE_ID; }
static long sync_file(long fd) {
  IO_STATUS_BLOCK io;
  return nt_result(NtFlushBuffersFile(NT_HANDLE(fd), &io));
}
static long file_exists(long dir, const char *name) {
  struct nt_name n;
  FILE_BASIC_INFORMATION info;
  if (!nt_name(&n, dir, name))
    return -2;
  long result = nt_result(NtQueryAttributesFile(&n.attributes, &info));
  nt_name_done(&n);
  return result;
}
/* New files belong to Administrators, not to the account that elevated. */
static void private_umask(void) {
  const void *owner = &administrators;
  HANDLE token;
  if (uid())
    return;
  if (NtOpenProcessToken(THIS_PROCESS, TOKEN_ADJUST_DEFAULT, &token) < 0 ||
      NtSetInformationToken(token, 4 /* TokenOwner */, &owner, sizeof(owner)) < 0)
    fail("cannot set the owner of new files");
  NtClose(token);
}
static long subdir(long dir, const char *name, int create);
static long open_root(const char **path) {
  char root[] = {**path, ':', '\\', 0};
  *path += 2;
  return subdir(AT_CWD, root, 0);
}
static long regular_at(long parent, const char *name) {
  long fd = open_file(parent, name, READ_FLAGS, 0);
  if (fd >= 0 && regular_file(fd, 0) < 0) {
    release_fd(fd);
    return -22;
  }
  return fd;
}
static void read_answer(char *s, u32 cap, const char *prompt, int hidden,
                        int from_stdin) {
  DWORD mode, n = 0, used;
  int ok = 1;
  if (from_stdin) {
    if (hidden && GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode))
      fail("redirect --stdin from a pipe or file");
    for (; n < cap && os_read(0, s + n, 1) > 0; ++n)
      if (s[n] == '\n')
        break;
  } else {
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0),
           out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (!GetConsoleMode(in, &mode))
      fail("no console; provide noninteractive options");
    SetConsoleCtrlHandler(0, 1); /* Ctrl+C ends the read, so the mode is restored */
    ok = SetConsoleMode(in, ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT |
                                (hidden ? 0 : ENABLE_ECHO_INPUT)) &&
         WriteFile(out, prompt, (DWORD)length(prompt), &used, 0) &&
         ReadFile(in, s, cap, &n, 0) && n && s[n - 1] == '\n';
    SetConsoleMode(in, mode);
    SetConsoleCtrlHandler(0, 0);
    if (hidden)
      WriteFile(out, "\r\n", 2, &used, 0);
    n -= ok;
  }
  if (n && n < cap && s[n - 1] == '\r')
    --n;
  while (from_stdin && n && n < cap && s[n - 1] == ' ') /* cmd's echo adds one */
    --n;
  for (u32 i = 0; i < n && i < cap; ++i)
    ok &= (u8)s[i] >= 32 && (u8)s[i] < 127;
  if (!ok || !n || n >= cap)
    fail("invalid or oversized input");
  s[n] = 0;
}
#if HUB_CLI
static int candidate_ip(const u8 *ip);
static int unique_address(long fd, u8 *address) {
  (void)fd;
  ULONG bytes = 65536;
  IP_ADAPTER_ADDRESSES *all = map_memory(bytes);
  int found = 0;
  if (!all)
    return 0;
  if (!IMPORT(L"iphlpapi.dll", GetAdaptersAddresses)(
          AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
          0, all, &bytes))
    for (IP_ADAPTER_ADDRESSES *a = all; a && found >= 0; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
        continue;
      for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
        const u8 *ip = (const u8 *)&((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr;
        if (!candidate_ip(ip))
          continue;
        if (found && load_le32(address) != load_le32(ip)) {
          found = -1; /* more than one */
          break;
        }
        memcpy(address, ip, 4);
        found = 1;
      }
    }
  unmap_memory(all, bytes);
  return found > 0;
}
#endif
