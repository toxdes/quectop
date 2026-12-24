static inline struct sockaddr_in socket_address(const struct endpoint *e) {
  struct sockaddr_in addr = {.sin_len = sizeof(addr), .sin_family = AF_INET,
                             .sin_port = e->port};
  memcpy(&addr.sin_addr, e->address, sizeof(e->address));
  return addr;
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
static inline long open_socket(int kind) {
  return prepare_socket(socket(AF_INET, kind, 0));
}
static inline long accept_socket(int listener) {
  return prepare_socket(accept(listener, NULL, NULL));
}
static inline long connect_socket(int fd, const struct endpoint *e) {
  struct sockaddr_in addr = socket_address(e);
  return result_code(connect(fd, (struct sockaddr *)&addr, sizeof(addr)));
}
static inline long send_socket(int fd, const void *data, size_t bytes) {
  return result_code(send(fd, data, bytes, MSG_DONTWAIT));
}
