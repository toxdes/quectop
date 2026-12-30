/* Darwin uses the system ABI. Only the shared code's retryable errors need
 * translation to the negative error numbers used by the Linux backend. */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdint.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/event.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/timex.h>
#include <time.h>
#include <unistd.h>
#undef OPEN_MAX /* protocol.h uses the name */

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed long long i64;
typedef signed short i16;
_Static_assert(sizeof(long) == 8, "64-bit Darwin required");

#define AT_CWD AT_FDCWD
#define RDONLY O_RDONLY
#define WRONLY O_WRONLY
#define RDWR O_RDWR
#define CREATE O_CREAT
#define EXCL O_EXCL
#define APPEND O_APPEND
#define NONBLOCK O_NONBLOCK
#define DIRECTORY O_DIRECTORY
#define NOFOLLOW O_NOFOLLOW
#define move_bytes memmove
#define exit_process _exit
#define close_file close
#define rename_file(dir,src,dst) renameat(dir, src, dir, dst)
#define lock_file(fd,nowait) flock(fd, LOCK_EX | ((nowait) ? LOCK_NB : 0))
#define unlock_file(fd) flock(fd, LOCK_UN)
#define seek_file lseek
#define truncate_file ftruncate
#define unmap_memory munmap
enum { N_pread, N_pwrite };

static inline long result_code(long result) {
  if (result >= 0)
    return result;
  switch (errno) {
  case EAGAIN: return -11;
  case EINPROGRESS: return -115;
  default: return -errno;
  }
}
static inline long open_file(int dir, const char *name, int flags, int mode) {
  return result_code(openat(dir, name, flags | O_CLOEXEC, mode));
}
static inline long os_read(int fd, void *p, size_t bytes) {
  return result_code(read(fd, p, bytes));
}
static inline long os_write(int fd, const void *p, size_t bytes) {
  return result_code(write(fd, p, bytes));
}
static inline long make_directory_mode(int dir, const char *name, int mode) {
  return result_code(mkdirat(dir, name, (mode_t)mode));
}
#define make_directory(dir,name) make_directory_mode(dir, name, 0755)
static inline long link_file(int dir, const char *name, int to) {
  return result_code(linkat(dir, name, to, name, 0));
}
static inline long remove_file(int dir, const char *name) {
  return result_code(unlinkat(dir, name, 0));
}
static inline long file_io(int op, int fd, void *data, size_t bytes, u64 offset) {
  return result_code(op == N_pwrite ? pwrite(fd, data, bytes, offset)
                                    : pread(fd, data, bytes, offset));
}
static inline long map_memory(size_t bytes) {
  return (long)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
}
static inline long map_input(int fd, size_t bytes) {
  return (long)mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
}
static inline long random_bytes(void *p, size_t n) {
  arc4random_buf(p, n);
  return (long)n;
}
static inline u64 clock_ns(int which) {
  /* Uptime excludes sleep for scheduling. Continuous time includes it for rates. */
  return clock_gettime_nsec_np(which == 0 ? CLOCK_REALTIME :
                               which == 7 ? CLOCK_MONOTONIC_RAW : CLOCK_UPTIME_RAW);
}
static inline int clock_synchronized(void) {
  struct ntptimeval ntp;
  int state = ntp_gettime(&ntp);
  return state >= 0 && state != TIME_ERROR;
}
static inline void sleep_until(u64 deadline) {
  for (;;) {
    u64 now = clock_ns(1);
    if (now >= deadline)
      return;
    u64 left = deadline - now;
    struct timespec delay = {(long)(left / 1000000000), (long)(left % 1000000000)};
    if (!nanosleep(&delay, NULL) || errno != EINTR)
      return;
  }
}
static inline void raise_file_limit(void) {
  struct rlimit limit;
  if (!getrlimit(RLIMIT_NOFILE, &limit) && limit.rlim_cur < 1024) {
    limit.rlim_cur = limit.rlim_max < 1024 ? limit.rlim_max : 1024;
    setrlimit(RLIMIT_NOFILE, &limit);
  }
}
/* On case-insensitive APFS, openat may have found another device's directory. */
static inline int exact_directory_name(int fd, const char *name) {
  struct attrlist attrs = {.bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_NAME};
  struct {
    u32 size;
    attrreference_t ref;
    char name[256];
  } result;
  if (fgetattrlist(fd, &attrs, &result, sizeof(result), 0) < 0 ||
      result.size > sizeof(result) || result.size < sizeof(u32) + sizeof(result.ref) ||
      result.ref.attr_dataoffset != (int)sizeof(result.ref) ||
      result.ref.attr_length > result.size - sizeof(u32) - sizeof(result.ref) ||
      result.ref.attr_length != strlen(name) + 1)
    return 0;
  return !memcmp(result.name, name, result.ref.attr_length);
}
