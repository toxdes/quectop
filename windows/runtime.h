/* Windows backend. Files use ntdll's handle-relative calls, the counterpart
 * of openat, and clocks read the page the kernel shares with every process.
 * Handles are multiples of 4 that fit 32 bits, so a long holds one, and 1 and
 * 2 still name stdout and stderr. Errors become the negative Linux numbers
 * that shared code checks. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#define POINTS windows_points
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winternl.h>
#include <winioctl.h>
#include <iphlpapi.h>
#undef POINTS
#undef interface
#undef small
#undef SERVICE_ACTIVE
#undef SERVICE_INACTIVE

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed long long i64;
typedef signed short i16;
#if !defined(__x86_64__)
#error "Supported Windows target: x86-64"
#endif

/* Not in the import headers; documented in the WDK. */
NTSTATUS NTAPI NtReadFile(HANDLE, HANDLE, void *, void *, PIO_STATUS_BLOCK, void *,
                          ULONG, u64 *, ULONG *);
NTSTATUS NTAPI NtWriteFile(HANDLE, HANDLE, void *, void *, PIO_STATUS_BLOCK,
                           const void *, ULONG, u64 *, ULONG *);
NTSTATUS NTAPI NtFlushBuffersFile(HANDLE, PIO_STATUS_BLOCK);
NTSTATUS NTAPI NtQueryAttributesFile(const OBJECT_ATTRIBUTES *, FILE_BASIC_INFORMATION *);
NTSTATUS NTAPI NtDelayExecution(BOOLEAN, i64 *);
NTSTATUS NTAPI NtQuerySecurityObject(HANDLE, SECURITY_INFORMATION, void *, ULONG, ULONG *);
NTSTATUS NTAPI NtSetSecurityObject(HANDLE, SECURITY_INFORMATION, const void *);
NTSTATUS NTAPI NtSetInformationToken(HANDLE, int, const void *, ULONG);
NTSTATUS NTAPI NtOpenProcessToken(HANDLE, ACCESS_MASK, HANDLE *);
NTSTATUS NTAPI NtQueryInformationToken(HANDLE, int, void *, ULONG, ULONG *);
NTSTATUS NTAPI RtlUnicodeToUTF8N(char *, ULONG, ULONG *, const WCHAR *, ULONG);
NTSTATUS NTAPI RtlUTF8ToUnicodeN(WCHAR *, ULONG, ULONG *, const char *, ULONG);
BOOLEAN NTAPI RtlQueryPerformanceCounter(LARGE_INTEGER *);
BOOLEAN NTAPI RtlQueryPerformanceFrequency(LARGE_INTEGER *);
BOOL WINAPI ProcessPrng(u8 *, size_t);
BOOLEAN NTAPI RtlEqualSid(const void *, const void *);

#define ALIGNED_INPUT _Alignas(8) /* system calls fill structures in it */
#define HOME_NAME "LOCALAPPDATA"
#define DATA_SUFFIX "\\" PROGRAM_NAME "\\data"
#define KEYS_SUFFIX "\\" PROGRAM_NAME "\\keys" /* beside data, which is served */
#define PRIVATE_HINT " that other accounts cannot read"
#define path_separator(c) ((c) == '/' || (c) == '\\')
#define absolute_path(p) ((p)[0] && (p)[1] == ':' && path_separator((p)[2]))
/* A program that opens a snapshot without sharing deletion blocks replacing it.
 * Readers then keep the older snapshot until the next publication. */
#define check_replaced(result, what) \
  do {                               \
    long replaced = (result);        \
    if (replaced != -16)             \
      check(replaced, what);         \
  } while (0)
#define AT_CWD (-100)
/* Access masks double as open flags; the rest use bits outside them. */
#define RDONLY FILE_GENERIC_READ
#define WRONLY FILE_GENERIC_WRITE
#define RDWR (FILE_GENERIC_READ | FILE_GENERIC_WRITE)
#define CREATE 0x01000000
#define EXCL 0x02000000
#define APPEND 0x04000000
#define DIRECTORY 0x08000000
#define NOFOLLOW 0x20000000
#define NONBLOCK 0
#define OPEN_FLAGS (CREATE | EXCL | APPEND | DIRECTORY | NOFOLLOW)
enum { N_pread, N_pwrite };

#define NT_HANDLE(fd) ((HANDLE)(LONG_PTR)(fd))
#define THIS_PROCESS ((HANDLE)-1)
#define exit_process(code) TerminateProcess(THIS_PROCESS, (UINT)(code))
#define close_file(fd) nt_result(NtClose(NT_HANDLE(fd)))
#define os_read(fd,p,n) nt_transfer(0, fd, p, n, 0)
#define os_write(fd,p,n) nt_transfer(1, fd, (void *)(p), n, 0)
#define file_io(op,fd,p,n,at) nt_transfer(op, fd, p, n, &(u64){at})
#define move_bytes memcpy /* forward copies, towards lower addresses */
/* Page-aligned pointers do not fit a long. */
#define map_memory(n) VirtualAlloc(0, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)
#define unmap_memory(p,n) VirtualFree(p, 0, MEM_RELEASE)
#define random_bytes(p,n) (ProcessPrng((u8 *)(p), n) ? (long)(n) : -5)

void *memcpy(void *dst, const void *src, size_t n) {
  void *d = dst;
  __asm__ volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
  return dst;
}
void *memset(void *dst, int value, size_t n) {
  void *d = dst;
  __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(value) : "memory");
  return dst;
}

static inline u32 to_utf8(char *out, u32 room, const WCHAR *text, u32 units) {
  ULONG bytes = 0; /* stops at the last whole character that fits */
  RtlUnicodeToUTF8N(out, room, &bytes, text, units * sizeof(WCHAR));
  return bytes;
}
static inline u32 wide_length(const WCHAR *s) {
  u32 n = 0;
  while (s[n])
    ++n;
  return n;
}

static long nt_result(NTSTATUS s) {
  switch ((u32)s) {
  case 0xc0000034: /* OBJECT_NAME_NOT_FOUND */
  case 0xc000003a: /* OBJECT_PATH_NOT_FOUND */
    return -2;
  case 0xc0000035: /* OBJECT_NAME_COLLISION */
    return -17;
  case 0xc0000043: /* SHARING_VIOLATION */
    return -16;
  }
  return s < 0 ? -5 : 0;
}

static void log_event(const char *text, unsigned long bytes);
/* Transfers at *at, or at the file position when at is 0. A process without a
 * console, such as a service, drops output and logs errors as events. */
static long nt_transfer(int writing, long fd, void *p, unsigned long bytes, u64 *at) {
  HANDLE h = NT_HANDLE(fd);
  if (fd <= 2) {
    DWORD written;
    h = GetStdHandle((DWORD)(-10 - fd)); /* STD_OUTPUT_HANDLE is -11 */
    if (!fd) /* a closed pipe ends the input */
      return ReadFile(h, p, bytes, &written, 0) ? (long)written : 0;
    if (h && h != INVALID_HANDLE_VALUE)
      return WriteFile(h, p, bytes, &written, 0) ? (long)written : -5;
    if (fd == 2)
      log_event(p, bytes);
    return (long)bytes;
  }
  IO_STATUS_BLOCK io;
  NTSTATUS s = writing ? NtWriteFile(h, 0, 0, 0, &io, p, bytes, at, 0)
                       : NtReadFile(h, 0, 0, 0, &io, p, bytes, at, 0);
  if ((u32)s == 0xc0000011) /* END_OF_FILE */
    return 0;
  return s < 0 ? nt_result(s) : (long)io.Information;
}

/* A name below an open directory, or any DOS path with AT_CWD. */
struct nt_name {
  OBJECT_ATTRIBUTES attributes;
  UNICODE_STRING text;
  WCHAR *owned; /* a DOS path's NT form, from the process heap */
  WCHAR buffer[264];
};
static WCHAR dos_path[1024];
static int nt_name(struct nt_name *n, long dir, const char *name) {
  u32 bytes = 0;
  while (name[bytes])
    ++bytes;
  WCHAR *w = dir == AT_CWD ? dos_path : n->buffer;
  ULONG room = dir == AT_CWD ? sizeof(dos_path) : sizeof(n->buffer), used;
  n->owned = 0;
  if (RtlUTF8ToUnicodeN(w, room - sizeof(WCHAR), &used, name, bytes) < 0)
    return 0;
  w[used / sizeof(WCHAR)] = 0;
  n->text = (UNICODE_STRING){(USHORT)used, (USHORT)used, w};
  if (dir == AT_CWD) {
    if (!RtlDosPathNameToNtPathName_U(w, &n->text, 0, 0))
      return 0;
    n->owned = n->text.Buffer;
  }
  InitializeObjectAttributes(&n->attributes, &n->text, OBJ_CASE_INSENSITIVE,
                             dir == AT_CWD ? 0 : NT_HANDLE(dir), 0);
  return 1;
}
static void nt_name_done(struct nt_name *n) {
  if (n->owned)
    RtlFreeUnicodeString(&n->text);
}
static long nt_create(long dir, const char *name, u32 access, u32 disposition,
                      u32 options, void *security) {
  struct nt_name n;
  IO_STATUS_BLOCK io;
  HANDLE h;
  if (!nt_name(&n, dir, name))
    return -2;
  n.attributes.SecurityDescriptor = security;
  long result = nt_result(NtCreateFile(
      &h, access, &n.attributes, &io, 0, FILE_ATTRIBUTE_NORMAL,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disposition,
      options | FILE_SYNCHRONOUS_IO_NONALERT, 0, 0));
  nt_name_done(&n);
  return result < 0 ? result : (long)(LONG_PTR)h;
}
static long open_file(long dir, const char *name, u32 flags, int mode) {
  (void)mode; /* new files inherit their directory's access list */
  u32 access = flags & ~(u32)OPEN_FLAGS;
  if (flags & APPEND)
    access &= ~(u32)FILE_WRITE_DATA; /* leaves append-only writes */
  long fd = nt_create(dir, name, access,
                      flags & EXCL ? FILE_CREATE : flags & CREATE ? FILE_OPEN_IF
                                                                  : FILE_OPEN,
                      (flags & DIRECTORY ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE) |
                          (flags & NOFOLLOW ? FILE_OPEN_REPARSE_POINT : 0),
                      0);
  /* FILE_CREATE never opens a link, so only existing names need a check. */
  if (fd >= 0 && (flags & (NOFOLLOW | EXCL)) == NOFOLLOW) {
    FILE_BASIC_INFORMATION info;
    IO_STATUS_BLOCK io;
    if (NtQueryInformationFile(NT_HANDLE(fd), &io, &info, sizeof(info),
                               FileBasicInformation) < 0 ||
        info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
      close_file(fd);
      return -40; /* ELOOP */
    }
  }
  return fd;
}
static long make_directory(long dir, const char *name) {
  long fd = nt_create(dir, name, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_CREATE,
                      FILE_DIRECTORY_FILE, 0);
  return fd < 0 ? fd : close_file(fd);
}
static long remove_file(long dir, const char *name) {
  long fd = nt_create(dir, name, DELETE | SYNCHRONIZE, FILE_OPEN,
                      FILE_DELETE_ON_CLOSE | FILE_NON_DIRECTORY_FILE |
                          FILE_OPEN_REPARSE_POINT,
                      0);
  return fd < 0 ? fd : close_file(fd);
}
/* FILE_RENAME_INFORMATION and FILE_LINK_INFORMATION share this layout. */
struct nt_target {
  u32 flags;
  HANDLE root;
  u32 bytes;
  WCHAR name[32];
};
static void set_target(struct nt_target *target, const char *name) {
  while (name[target->bytes])
    target->name[target->bytes] = (WCHAR)name[target->bytes], ++target->bytes;
  target->bytes *= sizeof(WCHAR);
}
/* POSIX semantics replace a file that a reader still holds open. File systems
 * without them take the plain class, which reads flags as ReplaceIfExists. */
static long rename_file(long dir, const char *from, const char *to) {
  /* REPLACE_IF_EXISTS | POSIX_SEMANTICS */
  struct nt_target target = {.flags = 3, .root = NT_HANDLE(dir)};
  set_target(&target, to);
  long fd = nt_create(dir, from, DELETE | SYNCHRONIZE, FILE_OPEN, FILE_OPEN_REPARSE_POINT,
                      0);
  if (fd < 0)
    return fd;
  IO_STATUS_BLOCK io;
  NTSTATUS s = NtSetInformationFile(NT_HANDLE(fd), &io, &target, sizeof(target),
                                    (FILE_INFORMATION_CLASS)65);
  if (nt_result(s) == -5)
    s = NtSetInformationFile(NT_HANDLE(fd), &io, &target, sizeof(target),
                             FileRenameInformation);
  close_file(fd);
  return nt_result(s);
}
static inline long link_file(long dir, const char *name, long to) {
  struct nt_target target = {.root = NT_HANDLE(to)};
  set_target(&target, name);
  long fd = nt_create(dir, name, FILE_WRITE_ATTRIBUTES | SYNCHRONIZE, FILE_OPEN,
                      FILE_OPEN_REPARSE_POINT, 0);
  if (fd < 0)
    return fd;
  IO_STATUS_BLOCK io;
  NTSTATUS s = NtSetInformationFile(NT_HANDLE(fd), &io, &target, sizeof(target),
                                    (FILE_INFORMATION_CLASS)11);
  close_file(fd);
  return nt_result(s);
}
static FILE_STANDARD_INFORMATION file_facts(long fd) {
  FILE_STANDARD_INFORMATION info = {0};
  IO_STATUS_BLOCK io;
  if (NtQueryInformationFile(NT_HANDLE(fd), &io, &info, sizeof(info),
                             FileStandardInformation) < 0)
    info.EndOfFile.QuadPart = -5;
  return info;
}
/* Directories cannot be locked, so owning one means holding its .lock file
 * open unshared. The system drops it with the process. Other files are locked
 * past any real offset: Windows locks are mandatory and must not block reads. */
static HANDLE directory_lock; /* the latest */
#define LOCK_BYTE(n) (&(OVERLAPPED){.Offset = (n), .OffsetHigh = 1U << 30})
static long lock_file(long fd, int nowait) {
  IO_STATUS_BLOCK io;
  if (!file_facts(fd).Directory)
    return LockFileEx(NT_HANDLE(fd),
                      LOCKFILE_EXCLUSIVE_LOCK | (nowait ? LOCKFILE_FAIL_IMMEDIATELY : 0), 0, 1,
                      0, LOCK_BYTE(0)) - 1;
  struct nt_name n;
  nt_name(&n, fd, ".lock");
  return nt_result(NtCreateFile(&directory_lock, DELETE | SYNCHRONIZE, &n.attributes, &io, 0,
                                FILE_ATTRIBUTE_HIDDEN, 0, FILE_OPEN_IF,
                                FILE_DELETE_ON_CLOSE | FILE_NON_DIRECTORY_FILE, 0, 0));
}
#define unlock_file(directory) ((void)(directory), NtClose(directory_lock))
/* Shared code only seeks to the end, for the size. */
#define seek_file(fd,offset,whence) ((i64)file_facts(fd).EndOfFile.QuadPart)
static long truncate_file(long fd, u64 bytes) {
  IO_STATUS_BLOCK io;
  return nt_result(NtSetInformationFile(NT_HANDLE(fd), &io, &bytes, sizeof(bytes),
                                        FileEndOfFileInformation));
}

/* A private copy: a mapped file could not be replaced. */
static inline void *map_input(long fd, i64 bytes) {
  void *p = map_memory((size_t)bytes);
  if (p && os_read(fd, p, (unsigned long)bytes) != bytes) {
    unmap_memory(p, bytes);
    p = 0;
  }
  return p;
}

/* KUSER_SHARED_DATA, at its fixed address: times in 100 ns, no system call. */
#define SHARED_U64(at) (*(const volatile u64 *)(0x7ffe0000ULL + (at)))
static u64 clock_ns(int which) {
  if (which == 0) /* SystemTime, from 1601 */
    return (SHARED_U64(0x14) - 116444736000000000ULL) * 100;
  if (which == 1) /* InterruptTime less its bias: excludes sleep */
    return (SHARED_U64(0x08) - SHARED_U64(0x3b0)) * 100;
  /* Rates divide by this, and the tick clocks step by up to 15.6 ms. */
  LARGE_INTEGER now, frequency;
  RtlQueryPerformanceCounter(&now);
  RtlQueryPerformanceFrequency(&frequency);
  u64 n = (u64)now.QuadPart, f = (u64)frequency.QuadPart;
  return n / f * 1000000000ULL + n % f * 1000000000ULL / f;
}
/* PCs keep time while off, so the wall clock always wins over stored windows. */
#define clock_synchronized() 1
static void sleep_until(u64 deadline) {
  u64 now = clock_ns(1);
  if (now < deadline) {
    i64 left = -(i64)((deadline - now + 99) / 100); /* negative: relative */
    NtDelayExecution(0, &left);
  }
}
/* Case-insensitive lookup may have found another device's directory. */
static inline int exact_directory_name(long fd, const char *name) {
  WCHAR text[512];
  u32 n = 0, units = GetFinalPathNameByHandleW(NT_HANDLE(fd), text, 512, VOLUME_NAME_NONE);
  while (name[n])
    ++n;
  if (units >= 512 || units <= n || text[units - n - 1] != '\\')
    return 0;
  for (u32 i = 0; i < n; ++i)
    if (text[units - n + i] != (u8)name[i])
      return 0;
  return 1;
}
