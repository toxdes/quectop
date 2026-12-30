/* Shared dashboard snapshot: little-endian revision, then UTF-8 JSON.
 * Accept only one bounded upload at a time. Check the session again at commit.
 */
#define BOARD_LIMIT (1024 * 1024)
static struct client *writer;
static u8 *upload;
static u32 received, expected;

static void cancel_upload(struct client *c) {
  if (c == writer) {
    unmap_memory(upload, expected);
    writer = 0;
  }
}
static void finish_upload(struct client *c) {
  if (received != expected)
    return;
  long fd =
      open_file(registry_dir, "boards.v1.bin", RDONLY | NOFOLLOW | NONBLOCK, 0);
  u8 old[4] = {0};
  int valid = fd == -2 || (fd >= 0 && regular_file(fd, 0) >= 0 &&
                           os_read(fd, old, 4) == 4);
  if (fd >= 0)
    close_file(fd);
  u32 rev = load_le32(old);
  const char *status = "200 OK";
  if (session_role(c->buffer) != ROLE_ADMIN)
    status = "403 Forbidden";
  else if (!valid)
    status = "500 Internal Server Error";
  else if (load_le32(upload) != rev)
    status = "409 Conflict";
  else {
    store_le32(upload, rev + 1);
    if (!persist_private("boards.v1.bin", upload, expected))
      status = "500 Internal Server Error";
  }
  cancel_upload(c);
  respond(c, status, 0, 0, 1);
}
static void read_upload(struct client *c) {
  long n =
      read_socket(c->fd, upload + received, expected - received);
  if (n == -4 || n == -11)
    return;
  if (n <= 0) {
    close_client(c);
    return;
  }
  received += (u32)n;
  finish_upload(c);
}
static void boards_request(struct client *c, u32 start) {
  if (prefix(c->buffer, "GET /boards.bin ")) {
    long fd =
        open_file(registry_dir, "boards.v1.bin", RDONLY | NOFOLLOW | NONBLOCK, 0);
    if (fd == -2) {
      respond(c, "200 OK", "application/octet-stream", 0, 0);
      return;
    }
    i64 size = fd >= 0 && regular_file(fd, 0) >= 0 ? seek_file(fd, 0, 2) : -1;
    if (size < 4 || size > BOARD_LIMIT) {
      if (fd >= 0)
        close_file(fd);
      respond(c, "500 Internal Server Error", 0, 0, 1);
      return;
    }
    c->file = fd;
    respond(c, "200 OK", "application/octet-stream", (u32)size, 0);
    return;
  }
  const char *s = field(c->buffer, "content-length");
  u64 n;
  if (writer) {
    respond(c, "409 Conflict", 0, 0, 1);
    return;
  }
  if (!number(&s, &n) || *s != '\r' || n < 6 || n > BOARD_LIMIT ||
      c->have - start > n || *field(c->buffer, "transfer-encoding")) {
    respond(c, "400 Bad Request", 0, 0, 1);
    return;
  }
  upload = (u8 *)map_bytes((unsigned long)n);
  if (!upload) {
    respond(c, "503 Service Unavailable", 0, 0, 1);
    return;
  }
  expected = (u32)n;
  received = c->have - start;
  writer = c;
  memcpy(upload, c->buffer + start, received);
  finish_upload(c);
}
