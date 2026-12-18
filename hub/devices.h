/* Never put secrets into a URL or include keys in the device listing. */
static u32 argument(const char *request, const char *header, char *out,
                    u32 cap) {
  const char *s = field(request, header);
  u32 n = 0;
  while (s[n] && s[n] != '\r' && n < cap)
    n++;
  if (!n || n == cap || s[n] != '\r')
    return 0;
  memcpy(out, s, n);
  out[n] = 0;
  return n;
}

static int persist_private(const char *name, const void *bytes, u32 size) {
  long fd = temporary_output_mode(registry_dir, ".pending", 0600);
  if (fd < 0)
    return 0;
  int ok = try_write_all(fd, bytes, size) && call4(A_fsync, fd, 0, 0, 0) == 0;
  return publish_output(registry_dir, ".pending", name, fd, ok) &&
         call4(A_fsync, registry_dir, 0, 0, 0) == 0;
}
static const char *device_request(struct client *c, struct registry *r,
                                  char *result) {
  if (prefix(c->buffer, "GET /admin/address ")) {
    suggest_address(c->fd, result);
    return 0;
  }
  long fd = regular_at(registry_dir, ".keys");
  if (fd < 0)
    return "500 Internal Server Error";
  long n =
      registry_private(fd) ? try_read_text(fd, r->data, sizeof(r->data)) : -1;
  release_fd(fd);
  if (n < 0)
    return "500 Internal Server Error";
  r->n = (u32)n;
  if (!registry_index(r))
    return "500 Internal Server Error";
  if (prefix(c->buffer, "GET /admin/devices ")) {
    char *p = result;
    for (u32 i = 0; i < r->count; i++) {
      if (invite_expiry(r->data + r->devices[i].start,
                        r->devices[i].end - r->devices[i].start))
        *p++ = '!';
      p = append(p, r->devices[i].name);
      *p++ = '\n';
    }
    *p = 0;
    return 0;
  }
  char name[HOST_ID_MAX + 1];
  u32 bytes = argument(c->buffer, "x-device", name, sizeof(name));
  if (!valid_id(name, bytes))
    return "400 Bad Request";
  int i = lookup_device(r, name);
  if (prefix(c->buffer, "POST /admin/revoke ")) {
    if (i < 0)
      return "404 Not Found";
    u32 start = r->devices[i].start;
    for (u32 j = r->devices[i].end; j < r->n; j++)
      r->data[start++] = r->data[j];
    r->n = start;
    if (!persist_private(".keys", r->data, r->n))
      return "500 Internal Server Error";
    for (u32 j = 0; j < MAX_PROBES; j++) {
      struct probe *a = &probes[j];
      if (a->fd >= 0 &&
          same_id(name, bytes, a->greeting->id, a->greeting->id_bytes))
        close_probe(a);
    }
    return 0;
  }
  char address[264];
  u32 len = argument(c->buffer, "x-endpoint", address, sizeof(address));
  if (!len || !valid_address(address))
    return "400 Bad Request";
  /* Replace only unclaimed invitations, under the same lock as claim_device. */
  if (prefix(c->buffer, "POST /admin/renew ")) {
    if (i < 0)
      return "404 Not Found";
    u32 start = r->devices[i].start, end = r->devices[i].end;
    if (!invite_expiry(r->data + start, end - start))
      return "412 Precondition Failed";
    for (u32 j = end; j < r->n; j++)
      r->data[start++] = r->data[j];
    r->n = start;
    r->count--;
  } else if (i >= 0)
    return "409 Conflict";
  if (r->count == REGISTRY_LIMIT ||
      r->n + bytes + INVITE_PREFIX + 69 + len >= sizeof(r->data) ||
      (host_count == MAX_HOSTS && !find_host(name, bytes)))
    return "507 Insufficient Storage";
  u8 key[32];
  if (call4(N_getrandom, (long)key, 32, 0, 0) != 32)
    return "503 Service Unavailable";
  char *p = r->data + r->n;
  if (r->n && p[-1] != '\n')
    *p++ = '\n';
  invite_prefix(p);
  p = append(p + INVITE_PREFIX, name);
  *p++ = ' ';
  as_hex(p, key);
  crypto_wipe(key, sizeof(key));
  /* Remember the endpoint only when this specific invitation is claimed. */
  memcpy(p + 64, " #", 2);
  memcpy(p + 66, address, len);
  p[66 + len] = '\n';
  if (!persist_private(".keys", r->data, (u32)(p + 67 + len - r->data)))
    return "500 Internal Server Error";
  p[64] = 0;
  char *out = append(append(result, "qt2_"), address);
  *out++ = '/';
  out = append(out, name);
  *out++ = '/';
  *append(out, p) = 0;
  return 0;
}
static void devices_api(struct client *c) {
  if (call4(N_flock, registry_dir, 6, 0, 0) < 0) {
    respond(c, "423 Locked", 0, 0, 1);
    return;
  }
  struct registry r = {0};
  char result[REGISTRY_LIMIT * (HOST_ID_MAX + 2) + 1] = {0};
  const char *error = device_request(c, &r, result);
  call4(N_flock, registry_dir, 8, 0, 0);
  crypto_wipe(&r, sizeof(r));
  if (error)
    respond(c, error, 0, 0, 1);
  else
    session_reply(c, "200 OK", 0, "text/plain", result);
  crypto_wipe(result, sizeof(result));
}

/* Verify the same invitation again under the writer lock. Concurrent
 * handshakes may have authenticated before another claim or revocation. */
static int commit_claim(struct greeting *g, const u8 *key, struct registry *r) {
  long fd = regular_at(registry_dir, ".keys");
  if (fd < 0)
    return 0;
  long n = registry_private(fd) ? try_read_text(fd, r->data, sizeof(r->data)) : -1;
  release_fd(fd);
  if (n < 0)
    return 0;
  r->n = (u32)n;
  if (!registry_index(r))
    return 0;
  for (u32 i = 0; i < r->count; i++) {
    char *name = r->devices[i].name;
    if (!same_id(name, (u32)length(name), g->id, g->id_bytes))
      continue;
    u32 start = r->devices[i].start, end = r->devices[i].end;
    char *row = r->data + start;
    u8 old[32], zero[32] = {0};
    u32 base = INVITE_PREFIX + g->id_bytes + 66;
    if (end - start < base ||
        !invite_valid(invite_expiry(row, end - start)) ||
        !from_hex(old, row + base - 65))
      return 0;
    int match = !crypto_verify32(old, g->invitation);
    crypto_wipe(old, 32);
    if (!match || !crypto_verify32(key, zero) || !crypto_verify32(key, g->invitation))
      return 0;
    char address[264] = {0};
    u32 extra = end - start - base;
    if (extra >= 3 && extra - 2 < sizeof(address) &&
        row[base - 1] == ' ' && row[base] == '#')
      memcpy(address, row + base + 1, extra - 2);
    char *p = append(row, name);
    *p++ = ' ';
    as_hex(p, key);
    p[64] = '\n';
    for (u32 j = end; j < r->n; j++)
      r->data[j - INVITE_PREFIX - extra] = r->data[j];
    if (!persist_private(".keys", r->data, r->n - INVITE_PREFIX - extra))
      return 0;
    if (valid_address(address))
      persist_private(".last-address", address, (u32)length(address));
    return 1;
  }
  return 0;
}
static int claim_device(struct greeting *g, const u8 *key) {
  if (call4(N_flock, registry_dir, 6, 0, 0) < 0)
    return 0;
  struct registry r = {0};
  int ok = commit_claim(g, key, &r);
  crypto_wipe(&r, sizeof(r));
  call4(N_flock, registry_dir, 8, 0, 0);
  return ok;
}
