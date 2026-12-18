/* Shared v2 history geometry: the probe writes it, the hub checks it, and the
 * v1 converter targets it. */
static const u32 spans[TIERS] = {3600,    86400,    604800,  2592000,
                                 7776000, 15552000, 31536000};

/* Device dimensions that fix a history layout. Metric order: cores; overall,
 * user, system, iowait, steal; CPU, memory and I/O pressure; drive busy; OOM
 * kills; memory, swap; temperature; frequencies; rates: interface
 * receive/transmit, drive read/write, swap activity; drive latencies. Memory
 * through frequencies keep bucket minimums. */
struct shape {
  u32 cores, frequencies, frequency_bits, interfaces, drives;
};
static inline u32 shape_small(const struct shape *s) {
  return s->cores + 12 + s->drives + s->frequencies;
}
static inline u32 shape_rates(const struct shape *s) {
  return 2 * (s->interfaces + s->drives) + 1;
}
static inline u32 shape_metrics(const struct shape *s) {
  return shape_small(s) + shape_rates(s) + s->drives;
}
static inline u32 shape_values(const struct shape *s) {
  return 10 * (s->cores + 10 + s->drives) + 4 + 12 +
         s->frequencies * s->frequency_bits + 14 * shape_rates(s) +
         9 * s->drives;
}
static inline u32 shape_lows(const struct shape *s) {
  return 32 + s->frequencies * s->frequency_bits;
}

static inline u32 publication_spacing(u32 interval, u32 publish) {
  return (publish + interval - 1) / interval * interval;
}

static inline u32 history_width(u32 points, u32 interval, u32 tier) {
  u32 width = (spans[tier] + points - 2) / (points - 1);
  u32 sampling = (interval + 999) / 1000;
  return tier == 0 && width < sampling ? sampling : width;
}

/* A record starts with its window index, start / width. */
static inline u32 index_bits(u32 width) {
  return bits_needed(0xffffffffU / width);
}
static inline u32 record_start(const u8 *record, u32 width) {
  u32 bits = index_bits(width);
  return (bits < 32 ? load_le32(record) & ((1U << bits) - 1)
                    : load_le32(record)) * width;
}
/* Peaks fall on samples, so offsets count whole seconds of the interval. */
static inline u32 peak_step(u32 interval) {
  return interval < 2000 ? 1 : interval / 1000;
}
static inline u32 offset_bits(u32 width, u32 interval) {
  return bits_needed((width - 1) / peak_step(interval));
}
static inline u32 bucket_bytes(u32 index, u32 metrics, u32 values, u32 lows,
                               u32 offsets) {
  return (index + metrics + 2 * values + lows + metrics * offsets + 7) / 8 + 4;
}
/* A 1h window exactly one sample interval wide holds one sample, where mean,
 * minimum and maximum agree, so its record keeps only the mean set. */
static inline int single_sample(u32 tier, u32 width, u32 interval) {
  return tier == 0 && width * 1000 == interval;
}
static inline u32 tier_record_bytes(const struct shape *s, u32 tier, u32 width,
                                    u32 interval) {
  u32 metrics = shape_metrics(s), values = shape_values(s);
  if (single_sample(tier, width, interval))
    return (index_bits(width) + metrics + values + 7) / 8 + 4;
  return bucket_bytes(index_bits(width), metrics, values, shape_lows(s),
                      offset_bits(width, interval));
}

/* History file header; metadata follows at HEADER_BYTES. */
static void history_header(u8 *h, u32 tier, u32 points, u32 interval,
                           u32 record_bytes, const struct shape *s, u32 id_bits,
                           const u8 *metadata, u32 metadata_bytes) {
  memset(h, 0, HEADER_BYTES);
  memcpy(h, "QUECTOPH", 8);
  store_le32(h + 8, QUECTOP_SCHEMA_VERSION);
  store_le32(h + 12, points);
  store_le32(h + 16, spans[tier]);
  store_le32(h + 20, history_width(points, interval, tier));
  store_le32(h + 24, interval);
  store_le32(h + 28, record_bytes);
  store_le32(h + 32, tier);
  store_le32(h + 36, s->cores);
  store_le32(h + 40, shape_metrics(s));
  store_le32(h + 44, HEADER_BYTES + metadata_bytes);
  store_le32(h + 48, id_bits);
  store_le16(h + 52, (u16)s->interfaces);
  store_le16(h + 54, (u16)s->drives);
  store_le16(h + 56, (u16)s->frequencies);
  h[58] = (u8)s->frequency_bits;
  store_le32(h + 60, hash_more(hash(h, HEADER_BYTES - 4), metadata,
                               metadata_bytes));
}

/* Rates in 0.001 B/s. Wire: mantissa(10), decimals(2), SI unit(2). */
#define NETWORK_MILLI_MAX 999000000000000ULL
static u16 network_pack(u64 milli) {
  u64 factor = 1000;
  u32 unit = 0;
  while (unit < 3 && milli / factor >= 1000) {
    factor *= 1000;
    ++unit;
  }
  for (;;) {
    u64 integer = milli / factor;
    u32 decimals = integer >= 100 ? 0 : integer >= 10 ? 1 : 2;
    u32 scale = decimals == 2 ? 100 : decimals == 1 ? 10 : 1;
    u64 divisor = factor / scale;
    u64 mantissa = milli / divisor + (milli % divisor >= (divisor + 1) / 2);
    if (mantissa <= 999)
      return (u16)(mantissa | (decimals << 10) | (unit << 12));
    if (decimals) {
      --decimals;
      scale = decimals ? 10 : 1;
      divisor = factor / scale;
      mantissa = milli / divisor + (milli % divisor >= (divisor + 1) / 2);
      if (mantissa <= 999)
        return (u16)(mantissa | (decimals << 10) | (unit << 12));
    }
    if (unit == 3)
      return 999 | (3 << 12);
    factor *= 1000;
    ++unit;
  }
}
/* log2(n) for n > 0, with 16 fraction bits. */
static u32 log2_fixed(u64 n) {
  u32 whole = bits_needed(n) - 1, fraction = 0;
  u64 y = whole >= 31 ? n >> (whole - 31) : n << (31 - whole); /* [1, 2) */
  for (u32 bit = 16; bit--;) {
    y = y * y >> 31;
    if (y >> 32) {
      y >>= 1;
      fraction |= 1U << bit;
    }
  }
  return whole << 16 | fraction;
}
/* Latency in ns. Wire: 0, or 500 ns x 2^((code - 1) / 20) up to code 511. */
static u16 latency_pack(u64 ns) {
  if (!ns)
    return 0;
  u32 log = log2_fixed(ns), floor = log2_fixed(500);
  if (log <= floor)
    return 1;
  u64 code = 1 + ((u64)(log - floor) * 20 + 32768) / 65536;
  return (u16)(code > 511 ? 511 : code);
}
static u64 network_unpack(u32 code) {
  u64 milli = (code & 1023) * 1000ULL;
  for (u32 unit = (code >> 12) & 3; unit; --unit)
    milli *= 1000;
  for (u32 decimals = (code >> 10) & 3; decimals; --decimals)
    milli /= 10;
  return milli;
}
