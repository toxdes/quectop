/* IPv4 endpoints. Socket types are nonblocking and close-on-exec. */
#ifdef __APPLE__
#define SOCKET_STREAM SOCK_STREAM
#define SOCKET_DATAGRAM SOCK_DGRAM
#define POLL_FAILED (POLLERR | POLLHUP | POLLNVAL)
#define poll_entry pollfd
#else
#define SOCKET_STREAM 0x80801
#define SOCKET_DATAGRAM 0x80802
#define SEND_FLAGS 0x4040 /* MSG_NOSIGNAL | MSG_DONTWAIT */
#define POLLIN 1
#define POLLOUT 4
#define POLL_FAILED 0x18 /* POLLERR | POLLHUP */
#define open_socket(kind) call4(N_socket, 2, kind, 0, 0)
#define accept_socket(fd) call4(N_accept, fd, 0, 0, 0x80800)
#define connect_socket(fd,e) call4(N_connect, fd, (long)(e), sizeof(*(e)), 0)
#define send_socket(fd,p,n) call6(N_send, fd, (long)(p), (long)(n), SEND_FLAGS, 0, 0)
struct poll_entry {
  int fd;
  short events, revents;
};
#endif

struct endpoint {
  u16 family, port; /* port and address in network byte order */
  u8 address[4], zero[8];
};
#ifdef __APPLE__
#include "darwin/net.h"
#endif

/* Parses "a.b.c.d" and advances *s past it. */
static int parse_ipv4(const char **s, u8 *address) {
  for (u32 i = 0; i < 4; ++i) {
    u64 n;
    if ((i && *(*s)++ != '.') || !number(s, &n) || n > 255)
      return 0;
    address[i] = (u8)n;
  }
  return 1;
}
static int parse_port(const char *s, struct endpoint *e) {
  u64 n;
  if (!number(&s, &n) || *s || !n || n > 65535)
    return 0;
  e->port = (u16)(n >> 8 | (n & 255) << 8);
  return 1;
}
static int wait_events(struct poll_entry *entries, u32 count, u64 deadline) {
  u64 now = clock_ns(1), left = deadline > now ? deadline - now : 0;
#ifdef __APPLE__
  return poll(entries, count, (int)((left + 999999) / 1000000));
#else
  struct timespec timeout = {left / 1000000000ULL, left % 1000000000ULL};
  long result = call6(N_ppoll, (long)entries, count, (long)&timeout, 0, 8, 0);
  return result == -4 ? 0 : (int)result;
#endif
}
