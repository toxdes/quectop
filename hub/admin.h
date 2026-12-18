static void load_admin(struct store *st) {
  long fd = stored(st, ".admin", 1);
  if (fd < 0)
    return;
  char record[67];
  u32 n = read_text(fd, record, sizeof(record));
  release_fd(fd);
  if (n == 1 && record[0] == '0')
    return;
  if (n != 65 || (record[0] != 'P' && record[0] != 'V') ||
      !from_hex(admin_digest, record + 1))
    fail("invalid admin verifier");
  /* Legacy public hubs now require sign-in too. */
  admin_enabled = 1;
}

static void admin_command(int argc, char **argv, char **env) {
  int user = argc == 4 && equal(argv[3], "--user");
  if (argc != 3 && !user)
    fail("expected admin enable, rotate, disable or private");
  if (!user && uid())
    fail("system changes require root");
  check(call4(A_prctl, 4, 0, 0, 0), "cannot disable core dumps");
  call4(A_umask, 077, 0, 0, 0);
  enum manager m = manager_for(user);
  require_manager(m);
  struct store st;
  if (!open_store(&st, user, 0, env))
    fail("run up first");
  lock_store(&st);
  check(stored(&st, "options", 1), "run up first");
  open_registry(&st, 0);
  load_admin(&st);
  const char *action = argv[2];
  int enable = equal(action, "enable"), rotate = equal(action, "rotate");
  if (enable && admin_enabled)
    fail("already enabled; use admin rotate");
  if (!enable && !admin_enabled)
    fail("run admin enable first");
  char token[73] = "qtadmin_", record[66];
  if (enable || rotate) {
    u8 random[32];
    if (call4(N_getrandom, (long)random, 32, 0, 0) != 32)
      fail("cannot generate admin key");
    as_hex(token + 8, random);
    crypto_wipe(random, 32);
    crypto_blake2b(admin_digest, 32, (u8 *)token, 72);
  } else if (equal(action, "disable"))
    admin_enabled = 0;
  else if (equal(action, "private")) {
    check(call4(N_flock, registry_dir, 6, 0, 0), "device registry busy");
    managed_group = user ? 0 : st.group;
    check(load_viewer(), "cannot read viewer settings");
    if (viewer_mode == VIEWER_OPEN) {
      check(call4(N_unlink, registry_dir, (long)".viewer", 0, 0),
            "cannot turn off public access");
      check(call4(A_fsync, registry_dir, 0, 0, 0), "cannot sync registry");
    }
  } else
    fail("unknown action; manage viewer access in the dashboard");
  record[0] = 'P';
  as_hex(record + 1, admin_digest);
  if (enable || admin_enabled)
    save(&st, ".admin", record, 65, 1);
  else
    save(&st, ".admin", "0", 1, 1);
  if (enable || rotate) {
    say(token);
    say("\n");
    crypto_wipe(token, sizeof(token));
  }
  if (control(m, ACTIVE, env) && !control(m, RESTART, env))
    fail("saved; stop the hub and restart it to apply the change");
  finish(0);
}

static int load_viewer(void) {
  long fd = regular_at(registry_dir, ".viewer");
  if (fd < 0)
    return fd == -2 ? 0 : -1;
  char record[129];
  long n = registry_private(fd) ? try_read_text(fd, record, sizeof(record)) : -1;
  if (n == 4 && prefix(record, "open"))
    viewer_mode = VIEWER_OPEN;
  else if (n == 128 && from_hex(viewer, record) && from_hex(viewer + 32, record + 64))
    viewer_mode = VIEWER_PASSWORD;
  release_fd(fd);
  return n < 0 ? -1 : 0;
}
