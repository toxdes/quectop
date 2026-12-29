/* IPv4 and IPv6 endpoints. Socket types are nonblocking and close-on-exec. */
#ifndef __linux__
#define SOCKET_STREAM SOCK_STREAM
#define SOCKET_DATAGRAM SOCK_DGRAM
#define POLL_FAILED (POLLERR | POLLHUP | POLLNVAL)
#define IPV6 AF_INET6
/* A peer that only finished sending also raises POLLHUP here. */
#define client_failed(e)                          \
  ((e)->revents & (POLLERR | POLLNVAL) ||         \
   ((e)->revents & POLLHUP && !((e)->revents & (e)->events)))
#else
#define SOCKET_STREAM 0x80801
#define SOCKET_DATAGRAM 0x80802
#define SEND_FLAGS 0x4040 /* MSG_NOSIGNAL | MSG_DONTWAIT */
#define POLLIN 1
#define POLLOUT 4
#define POLL_FAILED 0x18 /* POLLERR | POLLHUP */
#define client_failed(e) ((e)->revents & POLL_FAILED)
#define SOL_SOCKET 1
#define IPPROTO_TCP 6
#define IPPROTO_IPV6 41
#define TCP_NODELAY 1
#define IPV6_V6ONLY 26
#define LISTEN_OPTION 2 /* SO_REUSEADDR: restart without TIME_WAIT delay */
#define ACK_LIMIT 18 /* TCP_USER_TIMEOUT, milliseconds */
#define ack_limit(ms) (ms)
#define set_option(fd,level,name,value) \
  call6(N_setsockopt, fd, level, name, (long)(value), sizeof(*(value)), 0)
#define bind_socket(fd,e) call4(N_bind, fd, (long)(e), endpoint_bytes(e), 0)
#define listen_socket(fd,backlog) call4(N_listen, fd, backlog, 0, 0)
#define open_socket(family,kind) call4(N_socket, family, kind, 0, 0)
#define accept_socket(fd) call4(N_accept, fd, 0, 0, 0x80800)
#define connect_socket(fd,e) call4(N_connect, fd, (long)(e), endpoint_bytes(e), 0)
#define send_socket(fd,p,n) call6(N_send, fd, (long)(p), (long)(n), SEND_FLAGS, 0, 0)
#define NO_FAMILY -97 /* EAFNOSUPPORT */
#define IPV6 10 /* AF_INET6; IPv4 is 2 */
struct poll_entry {
  int fd;
  short events, revents;
};
#endif

/* sockaddr_in or sockaddr_in6: IPv4 uses 4 address bytes, IPv6 4 bytes of
 * flow information, 16 address bytes and a scope ID. */
struct endpoint {
  u16 family, port; /* port and address in network byte order */
  u8 address[24];
};
static u8 *ip_of(struct endpoint *e) { return e->address + (e->family == IPV6 ? 4 : 0); }
static u32 ip_bytes(const struct endpoint *e) { return e->family == IPV6 ? 16 : 4; }
static long endpoint_bytes(const struct endpoint *e) { return e->family == IPV6 ? 28 : 16; }
/* 0.0.0.0 or ::, and 127.0.0.0/8 or ::1. */
static int unspecified(struct endpoint *e) {
  u8 *ip = ip_of(e), any = 0;
  for (u32 i = 0; i < ip_bytes(e); ++i)
    any |= ip[i];
  return !any;
}
static int loopback(struct endpoint *e) {
  u8 *ip = ip_of(e), any = 0;
  if (e->family != IPV6)
    return ip[0] == 127;
  for (u32 i = 0; i < 15; ++i)
    any |= ip[i];
  return !any && ip[15] == 1;
}
#ifdef __APPLE__
#include "darwin/net.h"
#elif defined(_WIN32)
#include "windows/net.h"
#endif
#ifndef _WIN32
#define start_sockets() ((void)0)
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
#elif defined(_WIN32)
  return WSAPoll((WSAPOLLFD *)entries, count, (int)((left + 999999) / 1000000));
#else
  struct timespec timeout = {left / 1000000000ULL, left % 1000000000ULL};
  long result = call6(N_ppoll, (long)entries, count, (long)&timeout, 0, 8, 0);
  return result == -4 ? 0 : (int)result;
#endif
}
