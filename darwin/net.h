#define poll_entry pollfd
#define NO_FAMILY -EAFNOSUPPORT
#define LISTEN_OPTION SO_REUSEADDR /* restart without TIME_WAIT delay */
#define ACK_LIMIT TCP_RXT_CONNDROPTIME /* seconds */
#define ack_limit(ms) (((ms) + 999) / 1000)
#define set_option(fd,level,name,value) \
  setsockopt((int)(fd), level, name, value, sizeof(*(value)))
#define listen_socket(fd,backlog) result_code(listen((int)(fd), backlog))
/* struct endpoint has the Linux sockaddr layout. Darwin adds a length byte. */
static inline socklen_t socket_address(const struct endpoint *e,
                                       struct sockaddr_storage *out) {
  memset(out, 0, sizeof(*out));
  memcpy(out, e, (size_t)endpoint_bytes(e)); /* port, address and scope match */
  out->ss_len = (u8)endpoint_bytes(e);
  out->ss_family = (sa_family_t)e->family;
  return (socklen_t)out->ss_len;
}
static inline long prepare_socket(int fd) {
  if (fd < 0)
    return -1;
  int one = 1;
  if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}
static inline long open_socket(int family, int kind) {
  int fd = socket(family, kind, 0);
  return fd < 0 ? result_code(fd) : prepare_socket(fd);
}
static inline long accept_socket(int listener) {
  return prepare_socket(accept(listener, NULL, NULL));
}
static inline long bind_socket(int fd, const struct endpoint *e) {
  struct sockaddr_storage addr;
  socklen_t bytes = socket_address(e, &addr);
  return result_code(bind(fd, (struct sockaddr *)&addr, bytes));
}
static inline long connect_socket(int fd, const struct endpoint *e) {
  struct sockaddr_storage addr;
  socklen_t bytes = socket_address(e, &addr);
  return result_code(connect(fd, (struct sockaddr *)&addr, bytes));
}
static inline long send_socket(int fd, const void *data, size_t bytes) {
  return result_code(send(fd, data, bytes, MSG_DONTWAIT));
}
