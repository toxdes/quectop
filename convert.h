/* Converts history rings to the current layout: v1 rings once, and v2 rings
 * written for another device layout. Metrics map by identity: CPU and policy
 * IDs, interface and drive names. Metrics the source lacks stay invalid, and
 * those of removed devices are dropped. Each ring is written under a
 * temporary name and renamed, so an interrupted conversion resumes per file.
 * v1 files stay in place; 180d and 365d come from the v1 90d ring, weighting
 * each 90d window equally. */
#define V1_TIERS 5
static const char *const v1_files[V1_TIERS] = {
    "1h.v1.bin", "1d.v1.bin", "7d.v1.bin", "30d.v1.bin", "90d.v1.bin"};
#define DROPPED 0xffffffffU

/* The layout a conversion must produce; the hub derives it from v1. */
struct target {
  struct shape shape;
  u32 points, interval, id_bits, metadata_bytes;
  const u8 *metadata;
};
/* Metric positions. v1 lacks steal, drives, OOM kills, swap activity and
 * latencies. */
struct positions {
  u32 version, aggregate, pressure, busy, oom, memory, temp, frequency, small,
      rates, swap_activity, latency, metrics;
};
/* A ring layout: dimensions, metric positions and device metadata. */
struct device {
  struct shape shape;
  struct positions at;
  const u8 *metadata;
  u32 id_bits;
};
/* A mapped ring and how its records are laid out. v1 stores the window start
 * and peak offsets in seconds; v2 the window index and offsets in steps. */
struct source_ring {
  const u8 *map;
  u64 size;
  u32 width, record_bytes, header_bytes, index, offsets, step;
  int single;
};
/* One record in the target's metric order. Peaks are in seconds. */
struct decoded {
  u32 start;
  u8 *valid;
  u64 *mean, *high, *low;
  u32 *peak;
};

static void locate(struct device *d, u32 version) {
  const struct shape *s = &d->shape;
  struct positions *p = &d->at;
  p->version = version;
  p->aggregate = s->cores;
  p->pressure = s->cores + (version == 1 ? 4 : 5);
  p->busy = p->oom = p->swap_activity = DROPPED;
  if (version == 1) {
    p->memory = s->cores + 7;
  } else {
    p->busy = s->cores + 8;
    p->oom = p->busy + s->drives;
    p->memory = p->oom + 1;
  }
  p->temp = p->memory + 2;
  p->frequency = p->temp + 1;
  p->small = p->rates = p->frequency + s->frequencies;
  p->latency = p->rates + 2 * (s->interfaces + s->drives) + (version > 1);
  if (version > 1)
    p->swap_activity = p->latency - 1;
  p->metrics = p->latency + s->drives;
}
static u32 field_bits(const struct device *d, u32 k) {
  const struct positions *p = &d->at;
  return k == p->oom        ? 4
         : k < p->temp      ? 10
         : k == p->temp     ? 12
         : k < p->small     ? d->shape.frequency_bits
         : k < p->latency   ? 14
                            : 9;
}

static u64 take(const u8 *src, u32 *position, u32 bits) {
  u64 value = 0;
  for (u32 i = 0; i < bits; ++i, ++*position)
    value |= (u64)(src[*position >> 3] >> (*position & 7) & 1) << i;
  return value;
}
static u32 cpu_id(const struct device *d, u32 i) {
  u32 position = i * d->id_bits;
  return (u32)take(d->metadata, &position, d->id_bits);
}
static u32 policy_id(const struct device *d, u32 i) {
  u32 position = d->shape.cores * d->id_bits + i * (d->id_bits + 1);
  return (u32)take(d->metadata, &position, d->id_bits);
}
static u32 id_bytes_of(const struct shape *s, u32 id_bits) {
  return (s->cores * id_bits + s->frequencies * (id_bits + 1) + 7) / 8;
}
/* Interface names, then drive names: a length byte and the bytes. */
static const u8 *device_name(const struct device *d, u32 i) {
  const u8 *p = d->metadata + id_bytes_of(&d->shape, d->id_bits);
  while (i--)
    p += 1 + *p;
  return p;
}
static int same_device_name(const u8 *a, const u8 *b) {
  for (u32 i = 0; i <= *a; ++i)
    if (a[i] != b[i])
      return 0;
  return 1;
}
/* map[k]: the target position of source metric k, or DROPPED. */
static void identity_map(const struct device *f, const struct device *t,
                         u32 *map) {
  const struct positions *x = &f->at, *y = &t->at;
  for (u32 k = 0; k < x->metrics; ++k)
    map[k] = DROPPED;
  /* CPU and policy IDs ascend in both layouts. */
  for (u32 i = 0, j = 0; i < f->shape.cores && j < t->shape.cores;) {
    u32 a = cpu_id(f, i), b = cpu_id(t, j);
    if (a == b)
      map[i++] = j++;
    else if (a < b)
      ++i;
    else
      ++j;
  }
  for (u32 i = 0, j = 0;
       i < f->shape.frequencies && j < t->shape.frequencies;) {
    u32 a = policy_id(f, i), b = policy_id(t, j);
    if (a == b)
      map[x->frequency + i++] = y->frequency + j++;
    else if (a < b)
      ++i;
    else
      ++j;
  }
  for (u32 i = 0; i < 4 + (x->version > 1); ++i)
    map[x->aggregate + i] = y->aggregate + i;
  for (u32 i = 0; i < 3; ++i) {
    map[x->pressure + i] = y->pressure + i;
    map[x->memory + i] = y->memory + i; /* memory, swap, temperature */
  }
  if (x->oom != DROPPED) {
    map[x->oom] = y->oom;
    map[x->swap_activity] = y->swap_activity;
  }
  /* Rates follow device order: two per interface, then two per drive. */
  u32 fi = f->shape.interfaces, ti = t->shape.interfaces;
  for (u32 i = 0; i < fi + f->shape.drives; ++i) {
    u32 end = i < fi ? ti : ti + t->shape.drives;
    for (u32 j = i < fi ? 0 : ti; j < end; ++j)
      if (same_device_name(device_name(f, i), device_name(t, j))) {
        map[x->rates + 2 * i] = y->rates + 2 * j;
        map[x->rates + 2 * i + 1] = y->rates + 2 * j + 1;
        if (i >= fi) {
          map[x->busy + i - fi] = y->busy + j - ti;
          map[x->latency + i - fi] = y->latency + j - ti;
        }
        break;
      }
  }
}

/* A value set read in source order into target positions. */
static void read_values(const u8 *src, u32 *position, const struct device *f,
                        const u32 *map, u64 *values) {
  for (u32 k = 0; k < f->at.metrics; ++k) {
    u64 v = take(src, position, field_bits(f, k));
    if (map[k] != DROPPED)
      values[map[k]] = v;
  }
}
static void read_valid(const u8 *src, u32 *position, const struct device *f,
                       const struct device *t, const u32 *map, u8 *valid) {
  memset(valid, 0, t->at.metrics);
  for (u32 k = 0; k < f->at.metrics; ++k) {
    u8 v = (u8)take(src, position, 1);
    if (map[k] != DROPPED)
      valid[map[k]] = v;
  }
}
/* Frequencies saturate when the target has fewer frequency bits. */
static u64 fit(const struct device *t, u32 k, u64 v) {
  u64 top = (1ULL << t->shape.frequency_bits) - 1;
  return k >= t->at.frequency && k < t->at.small && v > top ? top : v;
}
static void write_values(u8 *dest, u32 *position, const struct device *t,
                         const u64 *values) {
  for (u32 k = 0; k < t->at.metrics; ++k)
    put(dest, position, fit(t, k, values[k]), field_bits(t, k));
}

/* Decodes a record into target order; 0 when empty or damaged. */
static int decode_record(const struct source_ring *r, const u8 *record,
                         const struct device *f, const struct device *t,
                         const u32 *map, struct decoded *d) {
  if (load_le32(record + r->record_bytes - 4) !=
      hash(record, r->record_bytes - 4))
    return 0;
  u32 position = 0;
  u64 window = take(record, &position, r->index);
  u32 start = f->at.version == 1 ? (u32)window : (u32)window * r->width;
  if (!start || start % r->width)
    return 0;
  u32 all = t->at.metrics, lows = t->at.small - t->at.memory;
  memset(d->mean, 0, all * sizeof(u64));
  memset(d->high, 0, all * sizeof(u64));
  memset(d->low, 0, lows * sizeof(u64));
  memset(d->peak, 0, all * sizeof(u32));
  d->start = start;
  read_valid(record, &position, f, t, map, d->valid);
  read_values(record, &position, f, map, d->mean);
  if (r->single) {
    memcpy(d->high, d->mean, all * sizeof(u64));
    return 1;
  }
  for (u32 k = f->at.memory; k < f->at.small; ++k) {
    u64 v = take(record, &position, field_bits(f, k));
    if (map[k] != DROPPED)
      d->low[map[k] - t->at.memory] = v;
  }
  read_values(record, &position, f, map, d->high);
  for (u32 k = 0; k < f->at.metrics; ++k) {
    u32 steps = (u32)take(record, &position, r->offsets);
    if (map[k] != DROPPED)
      d->peak[map[k]] = steps * r->step;
  }
  return 1;
}
static int decode_slot(const struct source_ring *r, u32 slot, u32 points,
                       const struct device *f, const struct device *t,
                       const u32 *map, struct decoded *d) {
  const u8 *record = r->map + r->header_bytes + (u64)slot * r->record_bytes;
  return decode_record(r, record, f, t, map, d) &&
         d->start / r->width % (points - 1) == slot;
}
static void encode_record(const struct decoded *d, const struct device *t,
                          u32 tier, u32 width, u32 interval, u8 *dest,
                          u32 record_bytes) {
  u32 position = 0;
  memset(dest, 0, record_bytes);
  put(dest, &position, d->start / width, index_bits(width));
  for (u32 k = 0; k < t->at.metrics; ++k)
    put(dest, &position, d->valid[k], 1);
  write_values(dest, &position, t, d->mean);
  if (!single_sample(tier, width, interval)) {
    for (u32 k = t->at.memory; k < t->at.small; ++k)
      put(dest, &position, fit(t, k, d->low[k - t->at.memory]),
          field_bits(t, k));
    write_values(dest, &position, t, d->high);
    for (u32 k = 0; k < t->at.metrics; ++k)
      put(dest, &position, d->peak[k] / peak_step(interval),
          offset_bits(width, interval));
  }
  store_le32(dest + record_bytes - 4, hash(dest, record_bytes - 4));
}

/* Running merge of v1 90d records into one wider window. v1 lacks OOM kills
 * and latencies, whose windows would need other merges. */
struct merge {
  u64 *sum;
  u32 *count;
};
static int is_rate(const struct device *t, u32 k) {
  return k >= t->at.rates && k < t->at.latency;
}
static void merge_record(struct merge *m, struct decoded *out,
                         const struct decoded *in, const struct device *t) {
  for (u32 k = 0; k < t->at.metrics; ++k) {
    if (!in->valid[k])
      continue;
    int rate = is_rate(t, k);
    u64 mean = rate ? network_unpack((u32)in->mean[k]) : in->mean[k];
    u64 high = rate ? network_unpack((u32)in->high[k]) : in->high[k];
    u64 best = rate ? network_unpack((u32)out->high[k]) : out->high[k];
    if (!m->count[k] || high > best) {
      out->high[k] = in->high[k];
      out->peak[k] = in->start - out->start + in->peak[k];
    }
    u32 low = k - t->at.memory;
    if (k >= t->at.memory && k < t->at.small &&
        (!m->count[k] || in->low[low] < out->low[low]))
      out->low[low] = in->low[low];
    m->sum[k] += mean;
    ++m->count[k];
    out->valid[k] = 1;
  }
}
static void finish_merge(struct merge *m, struct decoded *out,
                         const struct device *t) {
  for (u32 k = 0; k < t->at.metrics; ++k)
    if (m->count[k]) {
      u64 mean = (m->sum[k] + m->count[k] / 2) / m->count[k];
      out->mean[k] = is_rate(t, k) ? network_pack(mean) : mean;
    }
}

static void unmap_ring(struct source_ring *r) {
  if (r->map)
    call4(N_unmap, (long)r->map, (long)r->size, 0, 0);
  r->map = 0;
}
/* Maps a whole regular file of at least minimum bytes read-only; 0 when
 * absent or smaller. */
static const u8 *map_file(long dir, const char *name, u64 minimum, u64 *size) {
  long fd = openat(dir, name, RDONLY | NOFOLLOW | NONBLOCK, 0);
  if (fd < 0)
    return 0;
  i64 bytes = regular_file(fd, 0) < 0 ? -1 : seek_file(fd, 0, 2);
  long mapped = bytes > 0 && (u64)bytes >= minimum
                    ? call6(N_mmap, 0, (long)bytes, 1, 2, fd, 0) /* PRIVATE */
                    : -1;
  call4(N_close, fd, 0, 0, 0);
  if ((unsigned long)mapped >= (unsigned long)-4095)
    return 0;
  *size = (u64)bytes;
  return (const u8 *)mapped;
}
static long map_bytes(unsigned long bytes) {
  long mapped = call6(N_mmap, 0, (long)bytes, 3, 0x22, -1, 0);
  return (unsigned long)mapped >= (unsigned long)-4095 ? 0 : mapped;
}
static u32 v1_value_bits(const struct shape *s) {
  return 10 * (s->cores + 9) + 12 + s->frequencies * s->frequency_bits +
         28 * s->interfaces;
}
static void v1_ring(struct source_ring *r, u32 width, u32 record_bytes) {
  r->width = width;
  r->record_bytes = record_bytes;
  r->index = 32;
  r->offsets = bits_needed(width - 1);
  r->step = 1;
  r->single = 0;
}
/* Maps a v1 ring whose header matches 1h's layout; 0 when absent or not. */
static int map_v1(long dir, u32 tier, const u8 *first, struct source_ring *r) {
  u64 size = 0;
  if (!(r->map = map_file(dir, v1_files[tier], HEADER_BYTES, &size)))
    return 0;
  r->size = size;
  const u8 *h = r->map;
  u32 points = load_le32(h + 12), interval = load_le32(h + 24),
      cores = load_le32(h + 36), interfaces = load_le32(h + 52),
      frequencies = h[56] | (u32)h[57] << 8, frequency_bits = h[58],
      header_bytes = load_le32(h + 44), metrics = load_le32(h + 40),
      width = load_le32(h + 20);
  struct shape s = {cores, frequencies, frequency_bits, interfaces, 0};
  v1_ring(r, width, load_le32(h + 28));
  r->header_bytes = header_bytes;
  /* Every tier shares points, interval, the device fields and metadata. */
  int same = 1;
  for (u32 i = 12; first && same && i < header_bytes; ++i)
    same = (i >= 16 && i < 24) || (i >= 28 && i < 36) || (i >= 60 && i < 64) ||
           h[i] == first[i];
  if (!prefix((const char *)h, "QUECTOPH") || load_le32(h + 8) != 1 ||
      load_le32(h + 32) != tier || load_le32(h + 16) != spans[tier] || !same ||
      points < 16 || points > 10000 || interval < 100 || !cores ||
      cores > 1048576 || frequencies > cores || !frequency_bits ||
      frequency_bits > 16 || interfaces > 65535 || h[59] ||
      load_le32(h + 48) - 1 > 31 ||
      metrics != cores + 10 + frequencies + 2 * interfaces ||
      header_bytes < HEADER_BYTES + id_bytes_of(&s, load_le32(h + 48)) ||
      header_bytes > size ||
      (first && header_bytes != load_le32(first + 44)) ||
      width != history_width(points, interval, tier) ||
      r->record_bytes != bucket_bytes(32, metrics, v1_value_bits(&s),
                                      shape_lows(&s), bits_needed(width - 1)) ||
      size != header_bytes + (u64)(points - 1) * r->record_bytes ||
      load_le32(h + 60) != hash_more(hash(h, HEADER_BYTES - 4),
                                     h + HEADER_BYTES,
                                     header_bytes - HEADER_BYTES)) {
    unmap_ring(r);
    return 0;
  }
  return 1;
}
/* Interface and drive names fill the metadata after the IDs exactly. */
static int names_fit(const struct device *d, u32 metadata_bytes) {
  u32 at = id_bytes_of(&d->shape, d->id_bits);
  for (u32 i = 0; i < d->shape.interfaces + d->shape.drives; ++i) {
    if (at >= metadata_bytes || !d->metadata[at])
      return 0;
    at += 1 + d->metadata[at];
  }
  return at == metadata_bytes;
}
/* Maps a valid v2 ring with want's settings; 0 when absent or not. */
static int map_v2(long dir, u32 tier, const struct target *want,
                  struct source_ring *r, struct device *d) {
  u64 size = 0;
  if (!(r->map = map_file(dir, filenames[tier], HEADER_BYTES, &size)))
    return 0;
  r->size = size;
  const u8 *h = r->map;
  d->shape = (struct shape){load_le32(h + 36), h[56] | (u32)h[57] << 8, h[58],
                            h[52] | (u32)h[53] << 8, h[54] | (u32)h[55] << 8};
  d->id_bits = load_le32(h + 48);
  d->metadata = h + HEADER_BYTES;
  locate(d, 2);
  const struct shape *s = &d->shape;
  u32 width = load_le32(h + 20), interval = want->interval;
  r->width = width;
  r->record_bytes = load_le32(h + 28);
  r->header_bytes = load_le32(h + 44);
  if (!prefix((const char *)h, "QUECTOPH") || load_le32(h + 8) != 2 ||
      load_le32(h + 32) != tier || load_le32(h + 16) != spans[tier] ||
      load_le32(h + 12) != want->points || load_le32(h + 24) != interval ||
      !s->cores || s->cores > 1048576 || s->frequencies > s->cores ||
      !s->frequency_bits || s->frequency_bits > 16 || h[59] ||
      d->id_bits - 1 > 31 || load_le32(h + 40) != shape_metrics(s) ||
      r->header_bytes < HEADER_BYTES + id_bytes_of(s, d->id_bits) ||
      r->header_bytes > size ||
      width != history_width(want->points, interval, tier) ||
      r->record_bytes != tier_record_bytes(s, tier, width, interval) ||
      size != r->header_bytes + (u64)(want->points - 1) * r->record_bytes ||
      load_le32(h + 60) != hash_more(hash(h, HEADER_BYTES - 4),
                                     h + HEADER_BYTES,
                                     r->header_bytes - HEADER_BYTES) ||
      !names_fit(d, r->header_bytes - HEADER_BYTES)) {
    unmap_ring(r);
    return 0;
  }
  r->index = index_bits(width);
  r->offsets = offset_bits(width, interval);
  r->step = peak_step(interval);
  r->single = single_sample(tier, width, interval);
  return 1;
}

/* Two decoded records, a merge and a metric map for source metrics, u64
 * arrays first so each stays aligned. */
static u8 *decoding_scratch(const struct shape *s, u32 source_metrics,
                            struct decoded d[2], struct merge *m, u32 **map,
                            unsigned long *bytes) {
  unsigned long metrics = shape_metrics(s), lows = 3 + s->frequencies;
  *bytes = (5 * metrics + 2 * lows) * sizeof(u64) +
           (3 * metrics + source_metrics) * sizeof(u32) + 2 * metrics;
  u8 *base = (u8 *)map_bytes(*bytes);
  if (!base)
    return 0;
  u64 *wide = (u64 *)base;
  for (u32 i = 0; i < 2; ++i) {
    d[i].mean = wide, wide += metrics;
    d[i].high = wide, wide += metrics;
    d[i].low = wide, wide += lows;
  }
  m->sum = wide, wide += metrics;
  u32 *narrow = (u32 *)wide;
  d[0].peak = narrow, narrow += metrics;
  d[1].peak = narrow, narrow += metrics;
  m->count = narrow, narrow += metrics;
  *map = narrow, narrow += source_metrics;
  d[0].valid = (u8 *)narrow;
  d[1].valid = d[0].valid + metrics;
  return base;
}
/* A target ring: header and metadata, then empty record slots. */
static u8 *new_ring(const struct target *t, u32 tier, unsigned long *size) {
  u32 width = history_width(t->points, t->interval, tier),
      bytes = tier_record_bytes(&t->shape, tier, width, t->interval);
  *size = HEADER_BYTES + t->metadata_bytes + (unsigned long)(t->points - 1) * bytes;
  u8 *file = (u8 *)map_bytes(*size);
  if (file) {
    history_header(file, tier, t->points, t->interval, bytes, &t->shape,
                   t->id_bits, t->metadata, t->metadata_bytes);
    memcpy(file + HEADER_BYTES, t->metadata, t->metadata_bytes);
  }
  return file;
}
/* Writes file under a temporary name and renames it over the tier's ring.
 * With archive >= 0, the old ring is first linked there. 1 on success. */
static int replace_ring(long dir, u32 tier, const u8 *file, unsigned long size,
                        long archive) {
  const char *temporary = ".convert.tmp";
  long fd = temporary_output_mode(dir, temporary, 0644);
  int ok = fd >= 0 && try_write_all(fd, file, size);
  if (fd >= 0)
    ok &= call4(N_close, fd, 0, 0, 0) == 0;
  ok = ok && (archive < 0 || call6(N_linkat, dir, (long)filenames[tier],
                                   archive, (long)filenames[tier], 0, 0) == 0);
  ok = ok && call4(N_rename, dir, (long)temporary, dir, (long)filenames[tier]) == 0;
  if (!ok)
    call4(N_unlink, dir, (long)temporary, 0, 0);
  return ok;
}
static void target_device(const struct target *t, struct device *d) {
  d->shape = t->shape;
  d->metadata = t->metadata;
  d->id_bits = t->id_bits;
  locate(d, 2);
}

/* Writes v2 tier from rings[], a v1 ring per v1 tier. 1 on success. */
static int write_v1_tier(long dir, u32 tier, const struct source_ring *rings,
                         const struct device *f, const struct target *t,
                         const u32 *map, struct decoded *in,
                         struct decoded *out, struct merge *m) {
  struct device to;
  target_device(t, &to);
  u32 width = history_width(t->points, t->interval, tier),
      bytes = tier_record_bytes(&t->shape, tier, width, t->interval),
      header = HEADER_BYTES + t->metadata_bytes, slots = t->points - 1,
      metrics = to.at.metrics;
  unsigned long size;
  u8 *file = new_ring(t, tier, &size);
  if (!file)
    return 0;
  const struct source_ring *r = &rings[tier < V1_TIERS ? tier : V1_TIERS - 1];
  if (tier < V1_TIERS) {
    for (u32 slot = 0; slot < slots; ++slot)
      if (decode_slot(r, slot, t->points, f, &to, map, in))
        encode_record(in, &to, tier, width, t->interval,
                      file + header + (u64)slot * bytes, bytes);
  } else {
    /* Walk 90d windows oldest first, from the slot after the newest. */
    u32 newest = 0, newest_slot = 0;
    for (u32 slot = 0; slot < slots; ++slot)
      if (decode_slot(r, slot, t->points, f, &to, map, in) &&
          in->start > newest) {
        newest = in->start;
        newest_slot = slot;
      }
    out->start = 0;
    for (u32 j = 1; j <= slots; ++j) {
      if (!decode_slot(r, (newest_slot + j) % slots, t->points, f, &to, map, in))
        continue;
      u32 window = in->start / width * width;
      if (out->start && window != out->start) {
        finish_merge(m, out, &to);
        encode_record(out, &to, tier, width, t->interval,
                      file + header + (u64)(out->start / width % slots) * bytes,
                      bytes);
      }
      if (window != out->start) {
        memset(m->sum, 0, metrics * sizeof(u64));
        memset(m->count, 0, metrics * sizeof(u32));
        memset(out->valid, 0, metrics);
        memset(out->mean, 0, metrics * sizeof(u64));
        memset(out->high, 0, metrics * sizeof(u64));
        memset(out->peak, 0, metrics * sizeof(u32));
        out->start = window;
      }
      merge_record(m, out, in, &to);
    }
    if (out->start) {
      finish_merge(m, out, &to);
      encode_record(out, &to, tier, width, t->interval,
                    file + header + (u64)(out->start / width % slots) * bytes,
                    bytes);
    }
  }
  int ok = replace_ring(dir, tier, file, size, -1);
  call4(N_unmap, (long)file, (long)size, 0, 0);
  return ok;
}

static int v2_present(long dir, u32 tier) {
  long fd = openat(dir, filenames[tier], PATH_ONLY | NOFOLLOW, 0);
  if (fd >= 0)
    call4(N_close, fd, 0, 0, 0);
  return fd != -2;
}

/* want: the probe's current layout; 0 on the hub, which keeps v1's layout.
 * Returns the tiers written, -1 when a write failed, or -2 when v1 history
 * has other settings or is incomplete. */
static int convert_history(long dir, const struct target *want) {
  u32 missing = 0;
  for (u32 i = 0; i < TIERS; ++i)
    missing += !v2_present(dir, i);
  struct source_ring rings[V1_TIERS] = {{0}};
  if (!missing || !map_v1(dir, 0, 0, &rings[0]))
    return 0;
  int complete = 1;
  for (u32 i = 1; i < V1_TIERS; ++i)
    complete &= map_v1(dir, i, rings[0].map, &rings[i]);
  const u8 *h = rings[0].map;
  struct device v1 = {{load_le32(h + 36), h[56] | (u32)h[57] << 8, h[58],
                       load_le32(h + 52), 0},
                      {0},
                      h + HEADER_BYTES,
                      load_le32(h + 48)};
  locate(&v1, 1);
  struct target t = {v1.shape, load_le32(h + 12), load_le32(h + 24), v1.id_bits,
                     rings[0].header_bytes - HEADER_BYTES, v1.metadata};
  complete &= names_fit(&v1, t.metadata_bytes);
  if (want) {
    complete &= want->points == t.points && want->interval == t.interval;
    t = *want;
  }
  int written = complete ? 0 : -2;
  if (complete) {
    struct decoded d[2];
    struct merge m;
    struct device to;
    u32 *map;
    unsigned long scratch = 0;
    u8 *base = decoding_scratch(&t.shape, v1.at.metrics, d, &m, &map, &scratch);
    if (!base)
      written = -1;
    else {
      target_device(&t, &to);
      identity_map(&v1, &to, map);
    }
    for (u32 i = 0; base && written >= 0 && i < TIERS; ++i) {
      if (v2_present(dir, i))
        continue;
      if (!write_v1_tier(dir, i, rings, &v1, &t, map, &d[0], &d[1], &m))
        written = -1;
      else
        ++written;
    }
    if (base)
      call4(N_unmap, (long)base, (long)scratch, 0, 0);
  }
  for (u32 i = 0; i < V1_TIERS; ++i)
    unmap_ring(&rings[i]);
  return written;
}

static int same_device(const struct device *a, const struct device *b,
                       u32 metadata_bytes) {
  const struct shape *x = &a->shape, *y = &b->shape;
  if (x->cores != y->cores || x->frequencies != y->frequencies ||
      x->frequency_bits != y->frequency_bits || x->interfaces != y->interfaces ||
      x->drives != y->drives || a->id_bits != b->id_bits)
    return 0;
  for (u32 i = 0; i < metadata_bytes; ++i)
    if (a->metadata[i] != b->metadata[i])
      return 0;
  return 1;
}
/* Opens archive/<Unix seconds>/ in dir, creating both; negative on failure. */
static long archive_directory(long dir) {
  long rc = call4(N_mkdir, dir, (long)"archive", 0700, 0);
  if (rc < 0 && rc != -17)
    return rc;
  long root = openat(dir, "archive", RDONLY | DIRECTORY | NOFOLLOW, 0);
  if (root < 0)
    return root;
  char name[24];
  char *end = decimal(name, (u32)(clock_ns(0) / 1000000000ULL));
  *end = 0;
  for (u32 attempt = 0; attempt < 1000; ++attempt) {
    rc = call4(N_mkdir, root, (long)name, 0700, 0);
    if (rc != -17)
      break;
    *end = '-';
    *decimal(end + 1, attempt + 1) = 0;
  }
  long fd = rc < 0 ? rc : openat(root, name, RDONLY | DIRECTORY | NOFOLLOW, 0);
  call4(N_close, root, 0, 0, 0);
  return fd;
}
/* Converts v2 rings written for another device layout. Each old ring is
 * hard-linked under archive/<Unix seconds>/ before the converted ring
 * replaces it. Rings with other settings or damage stay for open_history to
 * reject. Returns the rings converted, or -1 on failure. */
static int relayout_history(long dir, const struct target *want) {
  struct device to;
  target_device(want, &to);
  long archive = -1;
  int converted = 0;
  for (u32 tier = 0; tier < TIERS && converted >= 0; ++tier) {
    struct source_ring r = {0};
    struct device from;
    if (!map_v2(dir, tier, want, &r, &from))
      continue;
    if (r.header_bytes - HEADER_BYTES == want->metadata_bytes &&
        same_device(&from, &to, want->metadata_bytes)) {
      unmap_ring(&r);
      continue;
    }
    if (archive < 0)
      archive = archive_directory(dir);
    struct decoded d[2];
    struct merge m;
    u32 *map;
    unsigned long scratch = 0, size = 0;
    u8 *base = archive >= 0 ? decoding_scratch(&want->shape, from.at.metrics,
                                               d, &m, &map, &scratch)
                            : 0;
    u8 *file = base ? new_ring(want, tier, &size) : 0;
    int ok = file != 0;
    if (ok) {
      identity_map(&from, &to, map);
      u32 width = r.width,
          bytes = tier_record_bytes(&want->shape, tier, width, want->interval),
          header = HEADER_BYTES + want->metadata_bytes;
      for (u32 slot = 0; slot < want->points - 1; ++slot)
        if (decode_slot(&r, slot, want->points, &from, &to, map, &d[0]))
          encode_record(&d[0], &to, tier, width, want->interval,
                        file + header + (u64)slot * bytes, bytes);
      ok = replace_ring(dir, tier, file, size, archive);
      call4(N_unmap, (long)file, (long)size, 0, 0);
    }
    if (base)
      call4(N_unmap, (long)base, (long)scratch, 0, 0);
    unmap_ring(&r);
    converted = ok ? converted + 1 : -1;
  }
  if (archive >= 0)
    call4(N_close, archive, 0, 0, 0);
  return converted;
}
