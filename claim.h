/* Only the short-lived setup command performs this exchange. */
static int claim_io(u8 *p, u32 n, int writing, u64 until) {
  while (n) {
    struct poll_entry ev = {(int)hub_fd, writing ? POLL_OUT : POLL_IN, 0};
    if (clock_ns(1) >= until || wait_events(&ev, 1, until) <= 0)
      return 0;
    long done = writing ? call6(N_send, hub_fd, (long)p, n, SEND_FLAGS, 0, 0)
                        : call4(N_read, hub_fd, (long)p, n, 0);
    if (done == -4 || done == -11)
      continue;
    if (done <= 0)
      return 0;
    p += done;
    n -= (u32)done;
  }
  return 1;
}

static int claim_exchange(const u8 *permanent, int recover) {
  u64 until = clock_ns(1) + 5000000000ULL;
  hub_connect();
  while (hub_state == HUB_RESOLVING) {
    struct poll_entry ev = {(int)hub_fd, POLL_IN, 0};
    if (clock_ns(1) >= until || wait_events(&ev, 1, until) <= 0)
      return 0;
    hub_resolved();
  }
  if (hub_state != HUB_CONNECTING)
    return 0;
  hub_greet(recover ? "QTOP" : "QTEN");
  u8 reply[2 + NOISE_HANDSHAKE_MIN];
  if (hub_state != HUB_GREETING ||
      !claim_io(outbox, outbox_end, 1, until) ||
      !claim_io(reply, sizeof(reply), 0, until) ||
      reply[0] != NOISE_HANDSHAKE_MIN || reply[1] ||
      noise_read(&hub_handshake, reply + 2, NOISE_HANDSHAKE_MIN) != 0)
    return 0;
  if (recover)
    return 1;
  noise_split(&hub_handshake, 1, &to_hub, &from_hub);
  u8 msg[2 + 32 + NOISE_TAG] = {32 + NOISE_TAG, 0};
  memcpy(msg + 2, permanent, 32);
  noise_seal(&to_hub, 0, 0, msg + 2, 32);
  return claim_io(msg, sizeof(msg), 1, until) &&
         claim_io(reply, 3 + NOISE_TAG, 0, until) &&
         reply[0] == 1 + NOISE_TAG && !reply[1] &&
         noise_open(&from_hub, 0, 0, reply + 2, 1 + NOISE_TAG) && reply[2] == 1;
}

/* Persist the new key before sending it. A lost receipt can be recovered
 * by authenticating with that key, without accepting the invitation twice. */
static void claim_token(struct store *st, struct registry *r) {
  char saved[129] = {0}, tag[65];
  u8 digest[32], permanent[32];
  crypto_blake2b(digest, 32, (u8 *)r->data, r->n);
  as_hex(tag, digest);
  long fd = stored(st, ".claim", 1);
  int retry = 0;
  if (fd >= 0) {
    retry = read_text(fd, saved, sizeof(saved)) == 128;
    release_fd(fd);
    retry = retry && !crypto_verify64((u8 *)tag, (u8 *)saved);
  }
  char *hex = r->data + r->n - 65;
  if (!from_hex(device_key, hex))
    fail("invalid invitation");
  if (retry) {
    if (!from_hex(permanent, saved + 64))
      fail("invalid pending key");
  } else {
    if (call4(N_getrandom, (long)permanent, 32, 0, 0) != 32)
      fail("cannot generate device key");
    memcpy(saved, tag, 64);
    as_hex(saved + 64, permanent);
    save(st, ".claim", saved, 128, 1);
  }
  host_id_bytes = (u8)length(r->devices[0].name);
  memcpy(host_id, r->devices[0].name, host_id_bytes);
  host_name_bytes = 1;
  host_name[0] = 'q';
  hub_has_secret = 1;
  hub_publication_ms = 30000;
  int ok = claim_exchange(permanent, 0);
  hub_disconnect();
  if (!ok && retry) {
    memcpy(device_key, permanent, 32);
    ok = claim_exchange(permanent, 1);
    hub_disconnect();
  }
  crypto_wipe(device_key, 32);
  if (!ok)
    fail("enrollment failed; check the hub and retry the same token, or request a new one if expired");
  as_hex(hex, permanent);
  hex[64] = '\n';
  crypto_wipe(permanent, 32);
  crypto_wipe(saved, sizeof(saved));
}
