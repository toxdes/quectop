/* Registry updates rewrite a bounded snapshot under the directory lock.
 * The wire protocol and existing NAME HEX credential files stay unchanged. */
#define REGISTRY_LIMIT (HUB_CLI ? 64 : 1)
struct registry {
  char data[REGISTRY_LIMIT * (HUB_CLI ? 405 : 130) + 1];
  u32 n, count;
  struct {
    u32 start, end;
    char name[HOST_ID_MAX + 1];
  } devices[REGISTRY_LIMIT];
};

static int lookup_device(const struct registry *r, const char *name) {
  for (u32 i = 0; i < r->count; i++)
    if (equal(r->devices[i].name, name))
      return (int)i;
  return -1;
}
static int registry_index(struct registry *r) {
  u32 pos = 0;
  while (pos < r->n) {
    u32 start = pos;
    while (pos < r->n && r->data[pos] != '\n')
      pos++;
    u32 n = pos - start;
    if (pos < r->n)
      pos++;
    const char *line = r->data + start, *id;
#if HUB_CLI
    if (invite_expiry(line, n)) {
      line += INVITE_PREFIX;
      n -= INVITE_PREFIX;
    }
#endif
    u32 at = 0, bytes;
    if (!word(line, n, &at, &id))
      continue;
    u8 key[KEY_BYTES];
    if (!parse_key_line(line, n, &id, &bytes, key) ||
        r->count == REGISTRY_LIMIT)
      return 0;
    u8 nonzero = 0;
    for (u32 i = 0; i < KEY_BYTES; i++)
      nonzero |= key[i];
    crypto_wipe(key, sizeof(key));
    if (!nonzero)
      return 0;
    char *name = r->devices[r->count].name;
    memcpy(name, id, bytes);
    name[bytes] = 0;
    if (lookup_device(r, name) >= 0)
      return 0;
    r->devices[r->count].start = start;
    r->devices[r->count++].end = pos;
  }
  return 1;
}
static void index_keys(struct registry *r) {
  if (!registry_index(r))
    fail("invalid or duplicate device key, or device limit exceeded");
}

/* Pin the inode before opening for I/O. Even a substituted device node
 * must not get opened by the privileged reader. */
static long regular_at(long parent, const char *name) {
  long pin = openat(parent, name, PATH_ONLY | CLOEXEC | NOFOLLOW, 0);
  if (pin < 0)
    return pin;
  if (regular_file(pin, 0) < 0) {
    release_fd(pin);
    return -22;
  }
  static const char base[] = "/proc/self/fd/";
  char path[sizeof(base) + 10], *p = path + sizeof(path) - 1;
  *p = 0;
  u32 value = (u32)pin;
  do {
    *--p = (char)('0' + value % 10);
    value /= 10;
  } while (value);
  p -= sizeof(base) - 1;
  memcpy(p, base, sizeof(base) - 1);
  long fd = openat(AT_CWD, p, RDONLY | CLOEXEC | NONBLOCK, 0);
  release_fd(pin);
  return fd;
}
/* Walk each component to reject symlinked ancestors on Linux 5.1 too. */
static long file_at_path(const char *path, const char *leaf) {
  if (*path != '/')
    fail("absolute path required");
  long dir = subdir(AT_CWD, "/", 0);
  char part[256];
  while (dir >= 0 && *path) {
    ++path;
    const char *end = path;
    while (*end && *end != '/')
      end++;
    if (end == path)
      continue;
    struct buffer b = BUFFER(part);
    push(&b, path, (unsigned long)(end - path));
    if (equal(part, "..") || equal(part, "."))
      fail("unsafe path component");
    long next = *end || leaf ? subdir(dir, part, 0) : regular_at(dir, part);
    release_fd(dir);
    dir = next;
    path = end;
  }
  if (leaf && dir >= 0) {
    long fd = regular_at(dir, leaf);
    release_fd(dir);
    return fd;
  }
  return dir;
}
static void import_keys(struct registry *r, const char *path) {
  long fd = file_at_path(path, 0);
  check(fd, "cannot open credential file");
  struct attrs a = attributes(fd);
  if (a.links != 1 || !private_file(fd))
    fail("import requires a private regular file with one link");
  r->n = read_text(fd, r->data, sizeof(r->data));
  release_fd(fd);
  index_keys(r);
}

#if HUB_CLI
static void open_registry(struct store *st, int create) {
  long rc = create ? call4(N_mkdir, st->dir, (long)".devices", 0700, 0) : -17;
  registry_dir = subdir(st->dir, ".devices", 0);
  check(registry_dir, "missing device registry; run up");
  struct attrs a = attributes(registry_dir);
  if (a.owner != st->owner)
    fail("unsafe registry owner");
  if (!rc && !st->user) {
    check(call4(A_fchown, registry_dir, 0, st->group, 0),
          "cannot set registry group");
    check(call4(A_fchmod, registry_dir, 0770, 0, 0), "cannot protect registry");
    a = attributes(registry_dir);
  }
  if ((a.mode & 0777) != (st->user ? 0700 : 0770) ||
      (!st->user && a.group != st->group))
    fail("unsafe registry permissions");
}
static long registry_file(struct store *st) {
  long fd = regular_at(registry_dir, ".keys");
  if (fd == -2)
    return -1;
  check(fd, "cannot open registry");
  struct attrs a = attributes(fd);
  if (a.links != 1 ||
      (a.mode != 0100600 &&
       (st->user || a.owner || a.group != st->group || a.mode != 0100640)))
    fail("unsafe device registry");
  return fd;
}
/* An address probes can reach: not 0.0.0.0 or [::]. */
static int valid_address(const char *s) {
  struct endpoint e;
  int name = parse_address(s, &e);
  return name > 0 || (!name && !unspecified(&e));
}
static void advertised(char *dest, const char *address, const char *listener) {
  struct buffer b = {dest, 0, 264};
  putstr(&b, address);
  if (!valid_address(dest)) { /* no port: take the listener's */
    const char *port = listener + length(listener);
    while (port > listener && port[-1] != ':')
      --port;
    putstr(&b, port - 1);
  }
  check_text(dest);
  if (!valid_address(dest))
    fail("--advertise needs a reachable hostname, IPv4 or [IPv6] address and "
         "optional port");
}
static void read_address(struct store *st, char *address) {
  long fd = stored(st, "address", 0);
  if (fd >= 0) {
    read_text(fd, address, 264);
    check_text(address);
    release_fd(fd);
  }
}
static void hub_enroll(struct store *st, struct settings *o, int first,
                       const char *path, const char *address, const char *name,
                       int add, int quiet) {
  struct registry r = {0};
  long fd = registry_file(st);
  if (path && !first)
    fail("credentials already exist");
  if (fd >= 0) {
    r.n = read_text(fd, r.data, sizeof(r.data));
    release_fd(fd);
    index_keys(&r);
    if (path) {
      /* Initial setup may have persisted keys before saving options. */
      struct registry imported = {0};
      import_keys(&imported, path);
      int same = imported.n == r.n && equal(imported.data, r.data);
      crypto_wipe(&imported, sizeof(imported));
      if (!same)
        fail("existing keys differ; refusing replacement");
    }
  } else if (!first)
    fail("managed keys missing");
  else if (path)
    import_keys(&r, path);
  char endpoint[264] = {0}, answer[264];
  if (add && !address) {
    read_address(st, endpoint);
    if (!*endpoint) {
      if (quiet)
        fail("supply --advertise on first use");
      read_answer(answer, sizeof(answer),
                  "Hub address reachable by probes: ", 0, 0);
      address = answer;
    }
  }
  if (address)
    advertised(endpoint, address, o->v[PROBES]);
  char credential[512];
  struct buffer token = BUFFER(credential);
  if (name) {
    int i = lookup_device(&r, name);
    if (add) {
      if (i >= 0)
        fail("device already registered");
      if (r.count == REGISTRY_LIMIT)
        fail("device limit reached");
      u8 key[KEY_BYTES];
      if (call4(N_getrandom, (long)key, sizeof(key), 0, 0) != sizeof(key))
        fail("cannot generate device key");
      char hex[2 * KEY_BYTES + 1];
      for (u32 j = 0; j < sizeof(key); j++) {
        hex[2 * j] = "0123456789abcdef"[key[j] >> 4];
        hex[2 * j + 1] = "0123456789abcdef"[key[j] & 15];
      }
      hex[sizeof(hex) - 1] = 0;
      crypto_wipe(key, sizeof(key));
      struct buffer b = {r.data, r.n, sizeof(r.data)};
      if (b.n && b.s[b.n - 1] != '\n')
        putstr(&b, "\n");
      char marker[INVITE_PREFIX + 1];
      invite_prefix(marker);
      putstr(&b, marker);
      putstr(&b, name);
      putstr(&b, " ");
      putstr(&b, hex);
      putstr(&b, "\n");
      r.n = b.n;
      putstr(&token, "qt2_");
      putstr(&token, endpoint);
      putstr(&token, "/");
      putstr(&token, name);
      putstr(&token, "/");
      putstr(&token, hex);
      putstr(&token, "\n");
      crypto_wipe(hex, sizeof(hex));
    } else {
      if (i < 0)
        fail("unknown device");
      u32 start = r.devices[i].start, end = r.devices[i].end;
      for (u32 j = end; j < r.n; j++)
        r.data[start++] = r.data[j];
      r.n = start;
    }
  }
  if (address)
    save(st, "address", endpoint, (u32)length(endpoint), 0);
  if (name || fd < 0) {
    struct store keys=*st;
    keys.dir=registry_dir;
    save(&keys, ".keys", r.data, r.n, 1);
  }
  crypto_wipe(&r, sizeof(r));
  if (add) {
    /* Quote [IPv6] so shells do not expand the brackets. */
    u32 quote = !quiet && *endpoint == '[';
    if (!quiet)
      note("Single-use token (10 minutes). Run on the probe:\necho ");
    write_all(1, "'", quote);
    write_all(1, credential, token.n - 1);
    write_all(1, "'", quote);
    if (!quiet)
      note(" | sudo quectop up --stdin"); /* keeps the token out of argv */
    write_all(1, "\n", 1);
    crypto_wipe(credential, sizeof(credential));
  }
}

static void hub_status(struct store *st, struct settings *o, int active) {
  char address[264] = {0};
  read_address(st, address);
  if (*address)
    print_pair("Advertise", address);
  long fd = registry_file(st);
  check(fd, "missing managed credentials");
  struct registry r = {0};
  r.n = read_text(fd, r.data, sizeof(r.data));
  release_fd(fd);
  index_keys(&r);
  crypto_wipe(r.data, sizeof(r.data));
  char *states[REGISTRY_LIMIT] = {0};
  const char *dir = o->v[DATA];
  if (dir) {
    long index = file_at_path(dir, "hosts.txt");
    if (index >= 0 && regular_file(index, 0) >= 0) {
      char rows[HOSTS_TEXT_MAX + 1];
      if (try_read_text(index, rows, sizeof(rows)) < 0) {
        rows[0] = 0;
        for (u32 i = 0; i < r.count; i++)
          states[i] = "unknown";
      }
      char *line = rows;
      while (*line) {
        char *end = line;
        while (*end && *end != '\n')
          ++end;
        if (*end)
          *end++ = 0;
        char *tab = line;
        while (*tab && *tab != '\t')
          ++tab;
        if (*tab) {
          *tab++ = 0;
          int i = lookup_device(&r, line);
          if (i >= 0 && (*tab == '1' || *tab == '0') && tab[1] == '\t')
            states[i] = active && *tab == '1' ? "connected" : "offline";
        }
        line = end;
      }
    }
    if (index >= 0)
      release_fd(index);
  }
  for (u32 i = 0; i < r.count; i++)
    print_pair(r.devices[i].name, states[i] ? states[i] : "pending");
}
#else
static char *split_token(char *part) {
  char *p = part;
  while (*p && *p != '/')
    ++p;
  if (!*p || p == part)
    fail("invalid device credential");
  *p++ = 0;
  return p;
}
static void probe_enroll(struct registry *r, struct settings *o,
                         char *credential, const char *path, int from_stdin, char *token_arg) {
  if (token_arg && (path || from_stdin)) fail("choose a single credential source");
  if (path) {
    if (from_stdin)
      fail("choose a single credential source");
    import_keys(r, path);
    if (!r->count || !o->v[HUB])
      fail("provide --hub and one device key");
    return;
  }
  if (o->v[HUB])
    fail("use --hub with --key-file to import a device");
  if (token_arg) {
    u32 n = (u32)length(token_arg);
    if (n >= 512 || !prefix(token_arg, "qt2_"))
      fail("--token requires a single-use invitation");
    memcpy(credential, token_arg, n + 1);
    crypto_wipe(token_arg, n);
  } else
    read_answer(credential, 512, "Device credential: ", 1, from_stdin);
  if (!prefix(credential, "qt1_") && !prefix(credential, "qt2_"))
    fail("invalid device credential");
  char *address = credential + 4;
  char *name = split_token(address), *hex = split_token(name);
  if (!valid_id(name, (u32)length(name)) || length(hex) != 2 * KEY_BYTES)
    fail("invalid device credential");
  struct buffer b = BUFFER(r->data);
  putstr(&b, name);
  putstr(&b, " ");
  putstr(&b, hex);
  putstr(&b, "\n");
  r->n = b.n;
  index_keys(r);
  o->v[HUB] = address;
  crypto_wipe(hex, 2 * KEY_BYTES);
}
#endif
