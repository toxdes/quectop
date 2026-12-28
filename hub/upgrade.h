/* Converts v1 replicas at startup so hosts that no longer connect stay
 * viewable. A connecting v2 probe replaces any replica whose layout differs. */

/* A converted snapshot: v1 input mapped read-only, v2 output in anonymous
 * memory of out_capacity bytes. Both are unmapped by finish_snapshot. */
struct snapshot {
  const u8 *in;
  u8 *out;
  u64 n, out_capacity;
};
/* Maps the v1 file when the v2 one is absent and the checksum holds. */
static int open_snapshot(long dir, const char *v1, const char *v2,
                         const char *magic, u64 minimum, struct snapshot *f) {
  long present = openat(dir, v2, PATH_ONLY | NOFOLLOW, 0);
  if (present >= 0) {
    call4(N_close, present, 0, 0, 0);
    return 0;
  }
  f->out = 0;
  if (!(f->in = map_file(dir, v1, minimum, &f->n)))
    return 0;
  if (f->n > 0xffffffffULL || !prefix((const char *)f->in, magic) ||
      load_le32(f->in + 8) != 1 ||
      load_le32(f->in + f->n - 4) != hash(f->in, (u32)f->n - 4)) {
    call4(N_unmap, (long)f->in, (long)f->n, 0, 0);
    return 0;
  }
  return 1;
}
/* Writes bytes of output, with their checksum, when ok; then unmaps. */
static void finish_snapshot(long dir, const char *name, struct snapshot *f,
                            int ok, u32 bytes) {
  if (ok) {
    store_le32(f->out + bytes, hash(f->out, bytes));
    replace_file(dir, ".convert.tmp", name, f->out, bytes + 4);
  }
  if (f->out)
    call4(N_unmap, (long)f->out, (long)f->out_capacity, 0, 0);
  call4(N_unmap, (long)f->in, (long)f->n, 0, 0);
}

/* disks v1 rows gain an inode byte (no inode counts) after the flags. */
static void convert_disks(long dir) {
  struct snapshot f;
  if (!open_snapshot(dir, "disks.v1.bin", DISKS_FILE, "QUECTOPD", 32, &f))
    return;
  const u8 *in = f.in;
  /* Each row of at least five bytes gains one. */
  u32 n = (u32)f.n, rows = load_le32(in + 20), at = 28, to = 28, ok = 1;
  f.out_capacity = f.n + f.n / 5;
  u8 *out = f.out = (u8 *)map_bytes(f.out_capacity);
  ok = out != 0;
  if (ok) {
    memcpy(out, in, 28);
    store_le32(out + 8, QUECTOP_DISK_SCHEMA_VERSION);
  }
  for (u32 i = 0; ok && i < rows; ++i) {
    u32 names = at + 5 <= n - 4 ? (in[at] | (u32)in[at + 1] << 8) +
                                      (in[at + 2] | (u32)in[at + 3] << 8)
                                : 0,
        values = at + 5 <= n - 4 ? (3 * ((in[at + 4] >> 1 & 63) + 1) + 7) / 8 : 0;
    ok = at + 5 <= n - 4 && (u64)at + 5 + values + names <= n - 4;
    if (ok) {
      memcpy(out + to, in + at, 5);
      out[to + 5] = 0;
      memcpy(out + to + 6, in + at + 5, values + names);
      at += 5 + values + names;
      to += 6 + values + names;
    }
  }
  finish_snapshot(dir, DISKS_FILE, &f, ok && at == n - 4, to);
}

/* live v1 to v2: header fields move, records gain steal, two empty tiers
 * follow, and service entries carry over unchanged. */
static void convert_live(long dir) {
  struct snapshot f;
  if (!open_snapshot(dir, "live.v1.bin", LIVE_FILE, "QUECTOPL", 148, &f))
    return;
  const u8 *in = f.in;
  u32 n = (u32)f.n;
  struct shape v1 = {load_le32(in + 52), load_le32(in + 120), load_le32(in + 124),
                     load_le32(in + 108), 0};
  u32 points = load_le32(in + 12), interval = load_le32(in + 16),
      metadata = load_le32(in + 128), pending = load_le32(in + 104);
  if (points < 16 || points > 10000 || interval < 100 || !v1.cores ||
      v1.cores > 1048576 || v1.frequencies > v1.cores || !v1.frequency_bits ||
      v1.frequency_bits > 16 || v1.interfaces > 65535 ||
      load_le32(in + 60) != v1.cores + 10 + v1.frequencies + 2 * v1.interfaces ||
      144 + (u64)metadata > n - 4) {
    finish_snapshot(dir, LIVE_FILE, &f, 0, 0);
    return;
  }
  struct device old_device = {v1, {0}, in + 144, load_le32(in + 56)},
                v2 = old_device;
  locate(&old_device, 1);
  locate(&v2, 2);
  if (old_device.id_bits - 1 > 31 || !names_fit(&old_device, metadata)) {
    finish_snapshot(dir, LIVE_FILE, &f, 0, 0);
    return;
  }
  struct decoded d[2];
  struct merge m;
  u32 *map;
  unsigned long scratch;
  u8 *base = decoding_scratch(&v1, old_device.at.metrics, d, &m, &map, &scratch);
  if (base)
    identity_map(&old_device, &v2, map);
  /* Bounded by the input plus the larger v2 header, latest sample, records
   * and pending buffer. */
  u32 widest = tier_record_bytes(&v1, TIERS - 1,
                                 history_width(points, interval, TIERS - 1), interval);
  f.out_capacity = f.n + LIVE_HEADER_BYTES +
                   (shape_metrics(&v1) + shape_values(&v1) + 7) / 8 +
                   (u64)(TIERS + 1) * widest + PENDING_BYTES;
  u8 *out = f.out = base ? (u8 *)map_bytes(f.out_capacity) : 0;
  if (!out) {
    if (base)
      call4(N_unmap, (long)base, (long)scratch, 0, 0);
    finish_snapshot(dir, LIVE_FILE, &f, 0, 0);
    return;
  }
  u32 v1_metrics = load_le32(in + 60), v1_values_bits = v1_value_bits(&v1),
      at = 144 + metadata, to = LIVE_HEADER_BYTES + metadata, ok = 1;
  memset(out, 0, LIVE_HEADER_BYTES);
  memcpy(out, in, 64); /* magic through metric count */
  store_le32(out + 8, QUECTOP_SCHEMA_VERSION);
  store_le32(out + 60, shape_metrics(&v1));
  for (u32 i = 0; i < TIERS; ++i) {
    store_le32(out + 64 + 4 * i, history_width(points, interval, i));
    if (i < V1_TIERS)
      store_le32(out + 92 + 4 * i, load_le32(in + 84 + 4 * i));
  }
  store_le16(out + 124, (u16)v1.interfaces);
  memcpy(out + 128, in + 112, 8);       /* swap KiB */
  memcpy(out + 136, in + 120, 8);       /* frequency count and bits */
  memcpy(out + 144, in + 128, 8);       /* metadata bytes, service count */
  memcpy(out + 152, in + 136, 8);       /* disks generated */
  memcpy(out + LIVE_HEADER_BYTES, in + 144, metadata);
  /* Latest sample: validity bits, then values. */
  u32 latest = (v1_metrics + v1_values_bits + 7) / 8, position = 0;
  ok &= at + latest <= n - 4;
  if (ok) {
    read_valid(in + at, &position, &old_device, &v2, map, d[0].valid);
    memset(d[0].mean, 0, shape_metrics(&v1) * sizeof(u64));
    read_values(in + at, &position, &old_device, map, d[0].mean);
    memset(out + to, 0, (shape_metrics(&v1) + shape_values(&v1) + 7) / 8);
    position = 0;
    for (u32 k = 0; k < shape_metrics(&v1); ++k)
      put(out + to, &position, d[0].valid[k], 1);
    write_values(out + to, &position, &v2, d[0].mean);
    at += latest;
    to += (position + 7) / 8;
  }
  /* Active records per tier, then the newest pending 1h records that fit. */
  u32 first = history_width(points, interval, 0),
      first_bytes = tier_record_bytes(&v1, 0, first, interval),
      capacity = PENDING_BYTES / first_bytes ? PENDING_BYTES / first_bytes : 1,
      keep = pending < capacity ? pending : capacity;
  store_le32(out + 120, keep);
  for (u32 i = 0; ok && i < TIERS + pending; ++i) {
    u32 tier = i < TIERS ? i : 0, width = history_width(points, interval, tier),
        old = i < V1_TIERS || i >= TIERS
                  ? bucket_bytes(32, v1_metrics, v1_values_bits,
                                 shape_lows(&v1), bits_needed(width - 1))
                  : 0,
        bytes = tier_record_bytes(&v1, tier, width, interval);
    int dropped = i >= TIERS && i - TIERS < pending - keep;
    if (at + old > n - 4) {
      ok = 0;
      break;
    }
    if (!dropped) {
      struct source_ring r;
      v1_ring(&r, width, old);
      if (old && decode_record(&r, in + at, &old_device, &v2, map, &d[0]))
        encode_record(&d[0], &v2, tier, width, interval, out + to, bytes);
      else
        memset(out + to, 0, bytes);
      to += bytes;
    }
    at += old;
  }
  /* Host name and service entries, unchanged. */
  ok &= at < n - 4;
  if (ok) {
    memcpy(out + to, in + at, n - 4 - at);
    to += n - 4 - at;
  }
  call4(N_unmap, (long)base, (long)scratch, 0, 0);
  finish_snapshot(dir, LIVE_FILE, &f, ok, to);
}

static void upgrade_hosts(void) {
  for (u32 i = 0; i < host_count; ++i) {
    struct host *h = &hosts[i];
    if (convert_history(h->dir, 0) == -1) {
      static const char message[] =
          PROGRAM_NAME ": cannot convert a v1 replica; check free space\n";
      call4(N_write, 2, (long)message, sizeof(message) - 1, 0);
      continue;
    }
    convert_live(h->dir);
    convert_disks(h->dir);
  }
}
