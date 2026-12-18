/* Device keys (--keys FILE): one "ID HEX" line per device, read again on every
 * connection so added and removed lines apply to the next one. When the file
 * exists, only listed devices may stream; probes beyond loopback require it. */
#define KEYS_PATH_MAX 1024

static char keys_path[KEYS_PATH_MAX];
static int keys_required;
#define PRIVATE_KEYS_FILE "keys must be a private regular file (mode 600)"

/* Copies $HOME/suffix or path into keys_path. */
static void set_keys_path(const char *path, char **env) {
  const char *suffix = "";
  if (!path) {
    for (; *env && !path; ++env)
      if (prefix(*env, "HOME="))
        path = *env + 5;
    if (!path || path[0] != '/')
      fail("HOME must be an absolute path; use --keys FILE");
    suffix = "/.config/" PROGRAM_NAME "/keys";
  }
  u32 a = (u32)length(path), b = (u32)length(suffix);
  if (!a || a + b >= KEYS_PATH_MAX)
    fail("--keys path is empty or too long");
  memcpy(keys_path, path, a);
  memcpy(keys_path + a, suffix, b + 1);
}

static int same_id(const char *a, u32 a_bytes, const char *b, u32 b_bytes) {
  u32 i = 0;
  while (i < a_bytes && i < b_bytes && a[i] == b[i])
    ++i;
  return i == a_bytes && i == b_bytes;
}
/* Copies id's key; zeros when no keys file is required. 0 when id is unlisted. */
static int device_key(const char *id, u32 id_bytes, u8 key[KEY_BYTES], int invite) {
  struct lines r = {
      .fd = openat(AT_CWD, keys_path, RDONLY | NONBLOCK | NOFOLLOW, 0)};
  memset(key, 0, KEY_BYTES);
  if (r.fd == -2 && !keys_required && managed_fd < 0) /* ENOENT */
    return 1;
  if (r.fd >= 0 && !(managed_fd >= 0 ? registry_private(r.fd) : private_file(r.fd))) {
    static const char exposed[] = PROGRAM_NAME ": " PRIVATE_KEYS_FILE "\n";
    write_all(2, exposed, sizeof(exposed) - 1);
    close_lines(&r);
    return 0;
  }
  const char *line, *listed;
  u32 n, listed_bytes;
  int found = 0;
  while (!found && next_line(&r, &line, &n)) {
    if (invite) {
      if (!invite_valid(invite_expiry(line, n)))
        continue;
      line += INVITE_PREFIX;
      n -= INVITE_PREFIX;
    }
    found = parse_key_line(line, n, &listed, &listed_bytes, key) &&
            same_id(listed, listed_bytes, id, id_bytes);
  }
  close_lines(&r);
  if (!found)
    crypto_wipe(key, KEY_BYTES);
  return found;
}
