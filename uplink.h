/* Optional replication to quectop-hub (--hub). Without it, the main loop only
 * sleeps and the hooks store a length or return.
 *
 * The probe opens a Noise handshake keyed by the device key (--key-file,
 * protocol.h); frames go out only after the hub proves it holds the same key.
 * After the ring headers, the hub replies with the newest bucket it holds per
 * tier. Each tier then backfills oldest-first from the local rings,
 * so an interrupted backfill resumes where it stopped. A tier still
 * backfilling ignores new buckets; its cursor reaches them. A hub name is
 * looked up again before every connect, without blocking sampling. Names try
 * IPv4 first and switch family only when a lookup finds no address or a
 * connection fails before streaming. */
#define OUTBOX_BYTES 32768
#define HUB_RETRY_MIN_NS 1000000000ULL
#define HUB_RETRY_MAX_NS 60000000000ULL
#define HUB_RESOLVE_NS 3000000000ULL
#define HUB_SETUP_NS 10000000000ULL
enum { HUB_OFF, HUB_IDLE, HUB_RESOLVING, HUB_CONNECTING, HUB_GREETING,
       HUB_RESUMING, HUB_STREAMING };
enum { OWE_LIVE = 1, OWE_DISKS = 2 };

static struct endpoint hub_endpoint;
static char hub_name[HOST_NAME_TEXT]; /* empty: hub_endpoint is literal */
static u32 hub_name_bytes, hub_nameserver, hub_publication_ms;
static u8 hub_has_secret, hub_key_warning, hub_ipv6;
static long hub_fd = -1;
static u8 hub_state, hub_owed, hub_received;
/* Noise message 2, then the sealed RESUME. */
#define HUB_REPLY_MAX (MESSAGE_HEADER + NOISE_HANDSHAKE_MIN)
#define SEALED_EXTRA (MESSAGE_HEADER + NOISE_TAG)
static u8 hub_reply[HUB_REPLY_MAX];
static struct noise hub_handshake;
static struct noise_cipher to_hub, from_hub;
/* Untouched .bss pages stay unmapped unless --hub is used. */
static u8 outbox[OUTBOX_BYTES];
static u32 outbox_start, outbox_end, live_bytes;
/* Next bucket start to send per tier; 0 once caught up. */
static u32 hub_cursor[TIERS];
/* Next attempt when idle, or the current setup phase's deadline. */
static u64 hub_retry_at, hub_backoff = HUB_RETRY_MIN_NS;
static char host_id[HOST_ID_MAX];
static u8 host_id_bytes;
static const char *key_file;
static u8 device_key[KEY_BYTES]; /* zero without --key-file */

/* The key file's "ID HEX" line sets both the host id and the key. */
static void read_key_file(void) {
  struct lines r = {
      .fd = open_file(AT_CWD, key_file, RDONLY | NONBLOCK | NOFOLLOW, 0)};
  check(r.fd, "cannot open --key-file");
  if (!private_file(r.fd))
    fail("--key-file must be a private regular file" PRIVATE_HINT);
  const char *line, *id;
  u32 bytes, id_bytes = 0;
  while (next_line(&r, &line, &bytes) &&
         !parse_key_line(line, bytes, &id, &id_bytes, device_key))
    id_bytes = 0;
  close_lines(&r);
  if (!id_bytes)
    fail("--key-file needs an \"ID HEX\" line from quectop-hub add");
  memcpy(host_id, id, id_bytes);
  host_id_bytes = (u8)id_bytes;
  for (u32 i = 0; i < KEY_BYTES; ++i)
    hub_has_secret |= device_key[i];
}
/* Host id: /etc/machine-id when present, otherwise the hostname. */
static void read_host_id(void) {
#ifndef __linux__
  if (!valid_id(host_name, host_name_bytes))
    fail("--hub needs a valid hostname or --key-file");
  host_id_bytes = host_name_bytes;
  memcpy(host_id, host_name, host_id_bytes);
#else
  long fd = open_file(AT_CWD, "/etc/machine-id", RDONLY, 0);
  long n = fd < 0 ? -1 : os_read(fd, input, 33);
  if (fd >= 0)
    close_file(fd);
  int hex = n >= 32;
  for (u32 i = 0; hex && i < 32; ++i)
    hex = (input[i] >= '0' && input[i] <= '9') ||
          (input[i] >= 'a' && input[i] <= 'f');
  host_id_bytes = hex ? 32 : host_name_bytes;
  memcpy(host_id, hex ? input : host_name, host_id_bytes);
  if (!host_id_bytes)
    fail("--hub needs /etc/machine-id or a hostname");
#endif
}

/* Returns room for a frame of bytes, sealed in place by outbox_seal, compacting
 * first if needed. */
static u8 *outbox_reserve(u32 bytes) {
  bytes += SEALED_EXTRA;
  if (OUTBOX_BYTES - outbox_end < bytes) {
    u32 used = outbox_end - outbox_start;
    if (OUTBOX_BYTES - used < bytes)
      return 0;
    move_bytes(outbox, outbox + outbox_start, used);
    outbox_start = 0;
    outbox_end = used;
  }
  return outbox + outbox_end + MESSAGE_HEADER;
}
static void outbox_seal(u32 bytes) {
  u8 *m = outbox + outbox_end;
  u32 sealed = bytes + NOISE_TAG;
  m[0] = (u8)sealed;
  m[1] = (u8)(sealed >> 8);
  noise_seal(&to_hub, 0, 0, m + MESSAGE_HEADER, bytes);
  outbox_end += MESSAGE_HEADER + sealed;
}
static int outbox_frame(u8 type, const void *head, u32 head_bytes,
                        const void *body, u32 body_bytes) {
  u32 bytes = head_bytes + body_bytes;
  u8 *p = outbox_reserve(FRAME_HEADER + bytes);
  if (!p)
    return 0;
  frame_header(p, type, bytes);
  memcpy(p + FRAME_HEADER, head, head_bytes);
  memcpy(p + FRAME_HEADER + head_bytes, body, body_bytes);
  outbox_seal(FRAME_HEADER + bytes);
  return 1;
}

static void hub_disconnect(void) {
  if (hub_state == HUB_STREAMING)
    mark_ready(0);
  if (hub_fd >= 0)
    close_socket(hub_fd);
  hub_fd = -1;
  if (hub_name_bytes && hub_state >= HUB_CONNECTING && hub_state < HUB_STREAMING)
    hub_ipv6 ^= 1;
  hub_state = HUB_IDLE;
  outbox_start = outbox_end = hub_received = 0;
  crypto_wipe(&hub_handshake, sizeof(hub_handshake));
  crypto_wipe(&to_hub, sizeof(to_hub));
  crypto_wipe(&from_hub, sizeof(from_hub));
  hub_retry_at = clock_ns(1) + hub_backoff;
  hub_backoff = hub_backoff * 2 < HUB_RETRY_MAX_NS ? hub_backoff * 2
                                                   : HUB_RETRY_MAX_NS;
}
static int parse_hub(const char *s) {
  int name = parse_address(s, &hub_endpoint);
  if (name < 0)
    return 0;
  memcpy(hub_name, s, (u32)name);
  hub_name_bytes = (u32)name;
  return 1;
}
static void hub_open(void) {
  if (!hub_has_secret && !loopback(&hub_endpoint)) {
    if (!hub_key_warning) {
      static const char message[] = PROGRAM_NAME ": --hub outside loopback needs a nonzero device key (--key-file)\n";
      os_write(2, message, sizeof(message) - 1);
      hub_key_warning = 1;
    }
    hub_disconnect();
    return;
  }
  hub_key_warning = 0;
  hub_fd = open_socket(hub_endpoint.family, SOCKET_STREAM);
  if (hub_fd < 0) {
    hub_disconnect();
    return;
  }
  int one = 1; /* frames are already batched */
  set_option(hub_fd, IPPROTO_TCP, TCP_NODELAY, &one);
  /* A hub that stops acknowledging, as on a lost route, drops the stream after
   * the hub's own idle limit instead of after the kernel's retransmissions. */
  u32 limit = ack_limit(transport_timeout_ms(hub_publication_ms));
  set_option(hub_fd, IPPROTO_TCP, ACK_LIMIT, &limit);
  hub_state = HUB_CONNECTING; /* an unreachable family fails here */
  long result = connect_socket(hub_fd, &hub_endpoint);
  if (result < 0 && result != -115) /* EINPROGRESS */
    hub_disconnect();
  else
    hub_retry_at = clock_ns(1) + HUB_SETUP_NS;
}
/* The next lookup asks the next nameserver. */
static void hub_resolve_failed(void) {
  ++hub_nameserver;
  hub_disconnect();
}
static void hub_connect(void) {
  if (hub_name_bytes) {
    memset(hub_endpoint.address, 0, sizeof(hub_endpoint.address));
    hub_endpoint.family = hub_ipv6 ? IPV6 : 2;
  }
  if (!hub_name_bytes || hosts_lookup(hub_name, hub_name_bytes, &hub_endpoint)) {
    hub_open();
    return;
  }
  struct endpoint server;
  nameserver(hub_nameserver, &server);
  u16 query_id;
  if (random_bytes(&query_id, sizeof(query_id)) != sizeof(query_id)) {
    hub_resolve_failed();
    return;
  }
  u8 *query = outbox + DNS_PACKET_BYTES + 1;
  u32 n = dns_query(query, query_id, hub_name, hub_name_bytes, &hub_endpoint);
  hub_fd = open_socket(server.family, SOCKET_DATAGRAM);
  if (hub_fd < 0 ||
      connect_socket(hub_fd, &server) < 0 ||
      send_socket(hub_fd, query, n) != (long)n) {
    hub_resolve_failed();
    return;
  }
  hub_state = HUB_RESOLVING;
  hub_retry_at = clock_ns(1) + HUB_RESOLVE_NS;
}
static void hub_resolved(void) {
  long n = read_socket(hub_fd, outbox, DNS_PACKET_BYTES + 1);
  if (n == -4 || n == -11)
    return;
  if (n < 0) {
    hub_resolve_failed();
    return;
  }
  int found = dns_answer(outbox, (u32)n, outbox + DNS_PACKET_BYTES + 1,
                         hub_name_bytes + 2, &hub_endpoint);
  if (!found)
    return;
  if (found < 0) { /* the nameserver works; try the other family */
    hub_ipv6 ^= 1;
    hub_disconnect();
    return;
  }
  close_socket(hub_fd);
  hub_fd = -1;
  hub_open();
}
/* Once connected: OPEN, then Noise message 1 carrying publish ms and hostname. */
static void hub_greet(const char *magic) {
  u8 *open = outbox + MESSAGE_HEADER, secret[NOISE_KEY];
  u32 open_bytes = 6 + host_id_bytes;
  memcpy(open, magic, 4);
  open[4] = PROTOCOL_VERSION;
  open[5] = host_id_bytes;
  memcpy(open + 6, host_id, host_id_bytes);
  outbox[0] = (u8)open_bytes;
  outbox[1] = 0;
  u8 payload[5 + sizeof(host_name)], *first = open + open_bytes;
  store_le32(payload, hub_publication_ms);
  payload[4] = host_name_bytes;
  memcpy(payload + 5, host_name, host_name_bytes);
  noise_start(&hub_handshake, open, open_bytes, device_key);
  if (random_bytes(secret, NOISE_KEY) != NOISE_KEY) {
    hub_disconnect();
    return;
  }
  u32 n = noise_write(&hub_handshake, secret, payload, 5u + host_name_bytes,
                      first + MESSAGE_HEADER);
  crypto_wipe(secret, sizeof(secret));
  first[0] = (u8)n;
  first[1] = (u8)(n >> 8);
  outbox_start = 0;
  outbox_end = MESSAGE_HEADER + open_bytes + MESSAGE_HEADER + n;
  hub_state = HUB_GREETING;
  hub_retry_at = clock_ns(1) + HUB_SETUP_NS;
}
/* Noise message 2 proves the hub holds the key; only then do frames flow. */
static void hub_handshaken(void) {
  if (noise_read(&hub_handshake, hub_reply + MESSAGE_HEADER, NOISE_HANDSHAKE_MIN) != 0) {
    hub_disconnect();
    return;
  }
  noise_split(&hub_handshake, 1, &to_hub, &from_hub);
  for (u32 i = 0; i < TIERS; ++i) {
    u8 *p = outbox_reserve(FRAME_HEADER + 1 + header_bytes);
    frame_header(p, FRAME_RING, 1 + header_bytes);
    p[FRAME_HEADER] = (u8)i;
    positioned(tiers[i].fd, p + FRAME_HEADER + 1, header_bytes, 0, 0);
    outbox_seal(FRAME_HEADER + 1 + header_bytes);
  }
  hub_state = HUB_RESUMING;
  hub_retry_at = clock_ns(1) + RESUME_TIMEOUT_MS * 1000000ULL;
}
static u32 resume_cursor(u32 active, u32 width, u32 held) {
  u32 span = (points - 1) * width;
  u32 from = active > span ? active - span : width;
  if (held >= from && held < active && held % width == 0)
    from = held + width;
  return from < active ? from : 0;
}

static void hub_resume(void) {
  u8 *f = hub_reply + MESSAGE_HEADER;
  if (!noise_open(&from_hub, 0, 0, f, RESUME_BYTES + NOISE_TAG) ||
      f[0] != FRAME_RESUME || f[1] != 4 * TIERS || f[2] || f[3]) {
    hub_disconnect();
    return;
  }
  for (u32 i = 0; i < TIERS; ++i) {
    const struct tier *t = &tiers[i];
    u32 held = load_le32(f + FRAME_HEADER + 4 * i);
    hub_cursor[i] = resume_cursor(t->active.start, t->width, held);
  }
  hub_owed = OWE_LIVE | OWE_DISKS;
  hub_state = HUB_STREAMING;
  mark_ready(1);
  hub_backoff = HUB_RETRY_MIN_NS;
}
static void hub_receive(void) {
  u32 expect = hub_state == HUB_GREETING   ? MESSAGE_HEADER + NOISE_HANDSHAKE_MIN
               : hub_state == HUB_RESUMING ? MESSAGE_HEADER + RESUME_BYTES + NOISE_TAG
                                           : 1;
  long n = read_socket(hub_fd, (hub_reply + hub_received), expect - hub_received);
  if (n == -4 || n == -11)
    return;
  /* EOF, an error, or bytes after RESUME: the hub sends nothing else. */
  if (n <= 0 || hub_state == HUB_STREAMING) {
    hub_disconnect();
    return;
  }
  hub_received += (u8)n;
  if (hub_received < expect)
    return;
  hub_received = 0;
  if (hub_reply[0] != (u8)(expect - MESSAGE_HEADER) || hub_reply[1])
    hub_disconnect();
  else if (hub_state == HUB_RESUMING)
    hub_resume();
  else
    hub_handshaken();
}

/* Queues backfill records until the outbox is full; 1 once caught up. */
static int hub_backfill(void) {
  for (u32 i = 0; i < TIERS; ++i) {
    const struct tier *t = &tiers[i];
    u32 bytes = t->record_bytes;
    while (hub_cursor[i]) {
      u32 start = hub_cursor[i];
      if (start >= t->active.start) {
        hub_cursor[i] = 0;
        break;
      }
      u8 *p = outbox_reserve(FRAME_HEADER + 1 + bytes);
      if (!p)
        return 0;
      hub_cursor[i] = start + t->width;
      u32 slot = start / t->width % (points - 1);
      u8 *record = p + FRAME_HEADER + 1;
      if (i == 0 && slot - pending_first < pending_count)
        memcpy(record, pending + (slot - pending_first) * bytes, bytes);
      else
        positioned(t->fd, record, bytes, header_bytes + (u64)slot * bytes, 0);
      if (record_start(record, t->width) != start ||
          load_le32(record + bytes - 4) != hash(record, bytes - 4))
        continue;
      frame_header(p, FRAME_RECORD, 1 + bytes);
      p[FRAME_HEADER] = (u8)i;
      outbox_seal(FRAME_HEADER + 1 + bytes);
    }
  }
  return 1;
}
/* Snapshots are replaced by the next one, so a full outbox skips them. */
static void hub_send_snapshots(void) {
  if ((hub_owed & OWE_LIVE) && live_bytes &&
      outbox_frame(FRAME_LIVE, live, live_bytes, 0, 0))
    hub_owed &= (u8)~OWE_LIVE;
  if (!(hub_owed & OWE_DISKS))
    return;
  long fd = open_file(live_directory_fd, DISKS_FILE, RDONLY | NOFOLLOW, 0);
  if (fd < 0)
    return;
  i64 size = seek_file(fd, 0, 2);
  u8 *p = 0;
  if (size <= 0 || size > OUTBOX_BYTES - FRAME_HEADER - SEALED_EXTRA)
    hub_owed &= (u8)~OWE_DISKS; /* unsendable; wait for the next snapshot */
  else if ((p = outbox_reserve(FRAME_HEADER + (u32)size)) &&
           file_io(N_pread, fd, p + FRAME_HEADER, (unsigned long)size, 0) == size) {
    frame_header(p, FRAME_DISKS, (u32)size);
    outbox_seal(FRAME_HEADER + (u32)size);
    hub_owed &= (u8)~OWE_DISKS;
  }
  close_file(fd);
}
static void hub_flush(void) {
  while (outbox_start < outbox_end) {
    long n = send_socket(hub_fd, (outbox + outbox_start), outbox_end - outbox_start);
    if (n == -4)
      continue;
    if (n == -11)
      return;
    if (n <= 0) {
      hub_disconnect();
      return;
    }
    outbox_start += (u32)n;
  }
  outbox_start = outbox_end = 0;
}

/* Hooks called while persisting. */
static void uplink_record(u32 tier, const u8 *record) {
  if (hub_state != HUB_STREAMING || hub_cursor[tier])
    return;
  u8 t = (u8)tier;
  if (!outbox_frame(FRAME_RECORD, &t, 1, record, tiers[tier].record_bytes))
    hub_disconnect(); /* reconnecting resumes after the hub's newest bucket */
}
static void uplink_live(u32 bytes) {
  live_bytes = bytes;
  hub_owed |= OWE_LIVE;
}
static void uplink_disks(void) { hub_owed |= OWE_DISKS; }

static void check_uplink_layout(void) {
  hub_publication_ms = publication_spacing(interval, publish);
  if (SEALED_EXTRA + FRAME_HEADER + live_capacity > OUTBOX_BYTES / 2 ||
      TIERS * (SEALED_EXTRA + FRAME_HEADER + 1 + header_bytes) > OUTBOX_BYTES / 2)
    fail("device layout too large for --hub");
  start_sockets();
  if (key_file)
    read_key_file();
  else
    read_host_id();
  if (!hub_has_secret && !hub_name_bytes && !loopback(&hub_endpoint))
    fail("--hub outside loopback needs a nonzero device key (--key-file)");
}

#ifndef _WIN32
/* Handle shutdown only between samples, with the history buffer stable. */
static int shutdown_fd = -1;
static int monitor_wait(struct poll_entry *socket, u64 deadline) {
  struct poll_entry events[2] = {{shutdown_fd, POLLIN, 0}};
  if (socket)
    events[1] = *socket;
  int n = wait_events(events, socket ? 2 : 1, deadline);
  if (events[0].revents & POLLIN) {
    flush_pending();
    finish(0);
  }
  if (socket)
    socket->revents = events[1].revents;
  return n;
}
#else
/* Held except while waiting, so a stop never flushes half a sample. */
static SRWLOCK busy = SRWLOCK_INIT;
static int monitor_wait(struct poll_entry *socket, u64 deadline) {
  int n = 0;
  ReleaseSRWLockExclusive(&busy);
  if (socket)
    n = wait_events(socket, 1, deadline);
  else
    sleep_until(deadline);
  AcquireSRWLockExclusive(&busy);
  return n;
}
#endif

/* Sleeps until the next sample, streaming to the hub meanwhile. */
static void wait_for_sample(u64 deadline) {
  if (hub_state == HUB_OFF) {
    monitor_wait(0, deadline);
    return;
  }
  for (;;) {
    u64 now = clock_ns(1);
    if (now >= deadline)
      return;
    if (hub_state == HUB_IDLE) {
      if (now >= hub_retry_at)
        hub_connect();
      if (hub_state == HUB_IDLE) {
        monitor_wait(0, hub_retry_at < deadline ? hub_retry_at : deadline);
        continue;
      }
    }
    if (hub_state != HUB_STREAMING && now >= hub_retry_at) {
      if (hub_state == HUB_RESOLVING)
        hub_resolve_failed();
      else
        hub_disconnect();
      continue;
    }
    if (hub_state == HUB_STREAMING && hub_backfill())
      hub_send_snapshots();
    struct poll_entry e = {(int)hub_fd, POLLIN, 0};
    if (hub_state == HUB_CONNECTING || outbox_start < outbox_end)
      e.events |= POLLOUT;
    u64 wake = hub_state != HUB_STREAMING && hub_retry_at < deadline
                   ? hub_retry_at
                   : deadline;
    if (monitor_wait(&e, wake) <= 0)
      continue;
    if (hub_state != HUB_STREAMING && clock_ns(1) >= hub_retry_at)
      continue;
    if (hub_state == HUB_RESOLVING) {
      if (e.revents & POLL_FAILED)
        hub_resolve_failed();
      else
        hub_resolved();
      continue;
    }
    if (e.revents & POLL_FAILED) {
      hub_disconnect();
      continue;
    }
    if (hub_state == HUB_CONNECTING) {
      hub_greet("QTOP"); /* connected */
      continue;
    }
    if (e.revents & POLLIN)
      hub_receive();
    if (hub_state != HUB_IDLE && (e.revents & POLLOUT))
      hub_flush();
  }
}
