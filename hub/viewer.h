/* The verifier lives outside the served tree. Allocate Argon2 workspace
 * only when checking or replacing a viewer password. */
static u8 viewer[64]; /* 32-byte salt, 32-byte Argon2id result */
/* .viewer holds the hex verifier, "open" for no password, or nothing. */
static enum { VIEWER_OFF, VIEWER_PASSWORD, VIEWER_OPEN } viewer_mode;
static int load_viewer(void);

static int viewer_hash(u8 out[32], const u8 salt[32], const char *password, u32 n) {
  enum { blocks = 19456, bytes = blocks * 1024 };
  long area = call6(N_mmap, 0, bytes, 3, 0x22, -1, 0);
  if ((unsigned long)area >= (unsigned long)-4095)
    return 0;
  crypto_argon2(out, 32, (void *)area,
                (crypto_argon2_config){CRYPTO_ARGON2_ID, blocks, 2, 1},
                (crypto_argon2_inputs){(const u8 *)password, salt, n, 32},
                crypto_argon2_no_extras);
  call4(N_unmap, area, bytes, 0, 0);
  return 1;
}

/* Printable ASCII up to the CRLF, at most 128 bytes; -1 otherwise. */
static int password_length(const char *key) {
  int n = 0;
  while (n <= 128 && key[n] >= ' ' && key[n] <= '~')
    n++;
  return n <= 128 && key[n] == '\r' ? n : -1;
}

static const char *change_viewer(const char *request) {
  int disable = prefix(request, "POST /admin/viewer/disable ");
  const char *key = field(request, "x-quectop-key");
  int n = disable || !*key ? 0 : password_length(key);
  if (n < 0 || prefix(key, "qtadmin_"))
    return "400 Bad Request";
  u8 next[64] = {0};
  if (n && (call4(N_getrandom, (long)next, 32, 0, 0) != 32 ||
            !viewer_hash(next + 32, next, key, (u32)n)))
    return "503 Service Unavailable";
  char record[129] = "open";
  if (n) {
    as_hex(record, next);
    as_hex(record + 64, next + 32);
  }
  if (call4(N_flock, registry_dir, 6, 0, 0) < 0)
    return "423 Locked";
  int saved = persist_private(".viewer", record, disable ? 0 : n ? 128 : 4);
  call4(N_flock, registry_dir, 8, 0, 0);
  if (!saved)
    return "500 Internal Server Error";
  /* A new verifier changes the viewer cookie, which signs viewers out. */
  memcpy(viewer, next, sizeof(viewer));
  viewer_mode = disable ? VIEWER_OFF : n ? VIEWER_PASSWORD : VIEWER_OPEN;
  return "200 OK";
}
