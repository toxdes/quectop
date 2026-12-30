/* Winsock keeps its own errors and handles. Map both to the shared shape. */
#define NO_FAMILY -97
#define LISTEN_OPTION SO_EXCLUSIVEADDRUSE /* SO_REUSEADDR would share the port */
#define ACK_LIMIT TCP_MAXRT /* seconds */
#define ack_limit(ms) (((ms) + 999) / 1000)
#define set_option(fd,level,name,value) \
  setsockopt((SOCKET)(fd), level, name, (const char *)(value), sizeof(*(value)))
#define listen_socket(fd,backlog) listen((SOCKET)(fd), backlog)
#define bind_socket(fd,e) \
  bind((SOCKET)(fd), (const struct sockaddr *)(e), (int)endpoint_bytes(e))
struct poll_entry {
  long long fd; /* -1 is INVALID_SOCKET */
  short events, revents;
};
_Static_assert(sizeof(struct poll_entry) == sizeof(WSAPOLLFD), "WSAPoll entry");

static long socket_result(long result) {
  if (result >= 0)
    return result;
  return WSAGetLastError() == WSAEWOULDBLOCK ? -11 : -5;
}
static void start_sockets(void) {
  WSADATA data;
  if (WSAStartup(0x0202, &data))
    fail("cannot start Winsock");
}
#define close_socket(fd) closesocket((SOCKET)(fd))
#define read_socket(fd,p,n) socket_result(recv((SOCKET)(fd), (char *)(p), (int)(n), 0))
#define send_socket(fd,p,n) socket_result(send((SOCKET)(fd), (const char *)(p), (int)(n), 0))
static long prepare_socket(SOCKET s) {
  u_long nonblocking = 1;
  if (s == INVALID_SOCKET)
    return WSAGetLastError() == WSAEAFNOSUPPORT ? NO_FAMILY : -1;
  if (ioctlsocket(s, FIONBIO, &nonblocking)) {
    closesocket(s);
    return -1;
  }
  return (long)s;
}
#define open_socket(family,kind) prepare_socket(socket(family, kind, 0))
#define accept_socket(fd) prepare_socket(accept((SOCKET)(fd), 0, 0))
static inline long connect_socket(long fd, const struct endpoint *e) {
  long result = socket_result(
      connect((SOCKET)fd, (const struct sockaddr *)e, (int)endpoint_bytes(e)));
  return result == -11 ? -115 : result; /* EINPROGRESS */
}
