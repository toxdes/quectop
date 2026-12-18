/* Sample layout and packed metric values. */
struct values {
  u16 *small;
  u64 *net;
};
struct sample {
  struct values value;
  u32 sec;
  u8 *valid;
};
static struct sample latest;
static u8 *id_wire;
static u32 core_count, metrics, small_count, id_bits, id_bytes, latest_bytes,
    header_bytes, metadata_bytes, value_bits, frequency_bits;
/* Metrics from memory_index to small_count also keep bucket minimums. */
static u32 overall_index, user_index, system_index, iowait_index, steal_index,
    pressure_index, drive_index, oom_index, memory_index, swap_index,
    temp_index, frequency_index, swap_activity_index, latency_index, low_count,
    low_bits, rate_count, peak_seconds;

static u64 value_get(const struct values *v, int k) {
  return k < (int)small_count ? v->small[k] : v->net[k - small_count];
}
static void value_set(struct values *v, int k, u64 n) {
  if (k < (int)small_count)
    v->small[k] = (u16)n;
  else
    v->net[k - small_count] = n;
}
static u16 percentage(u64 used, u64 total) {
  if (used > total || !total)
    fail("invalid percentage counters");
  return (u16)((used * 1000 + total / 2) / total);
}
static u32 value_width(u32 k) {
  return k == oom_index        ? 4
         : k < temp_index      ? 10
         : k == temp_index     ? 12
         : k < small_count     ? frequency_bits
         : k < latency_index   ? 14
                               : 9;
}
/* OOM kills saturate at 15; rates and latencies use their wire codes. */
static u64 pack_metric(u32 k, u64 n) {
  return k == oom_index        ? (n > 15 ? 15 : n)
         : k < small_count     ? n
         : k < latency_index   ? network_pack(n)
                               : latency_pack(n);
}
static int is_valid(u32 k) { return (latest.valid[k >> 3] >> (k & 7)) & 1; }
static void set_valid(u32 k) { latest.valid[k >> 3] |= (u8)(1U << (k & 7)); }
static void pack_values(u8 *dest, u32 *position, const struct values *v) {
  for (u32 k = 0; k < metrics; ++k)
    put(dest, position, pack_metric(k, value_get(v, k)), value_width(k));
}
