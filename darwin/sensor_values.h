/* Some SMC channels return fixed 8 or 10 degree placeholders. */
static int valid_temperature(double celsius) {
  return celsius > 10 && celsius <= 150;
}
/* The hottest sensor, as CPU package sensors on Linux report. */
static void add_temperature(double *hottest, double celsius) {
  if (valid_temperature(celsius) && celsius > *hottest)
    *hottest = celsius;
}
static double smc_celsius(const u8 *data, u32 bytes) {
  if (bytes == 2) /* sp78, signed big-endian fixed point */
    return (i16)(data[0] << 8 | data[1]) / 256.0;
  float value;
  memcpy(&value, data, sizeof(value));
  return value;
}

/* IORegistry frequency/voltage pairs use Hz on M1–M3 and kHz on newer SoCs. */
#define MAX_STATES 64
struct frequency_table {
  u32 count;
  u16 mhz[MAX_STATES];
};
static inline int decode_frequencies(struct frequency_table *table, const u8 *data,
                                     size_t bytes) {
  if (!bytes || bytes % 8 || bytes / 8 > MAX_STATES)
    return 0;
  u32 unit = load_le32(data) >= 100000000 ? 1000000 : 1000;
  for (u32 i = 0; i < bytes / 8; ++i) {
    u32 mhz = load_le32(data + 8 * i) / unit;
    if (mhz < 100 || mhz > 10000 || (i && mhz < table->mhz[i - 1]))
      return 0;
    table->mhz[i] = (u16)mhz;
  }
  table->count = (u32)(bytes / 8);
  return 1;
}

/* Only time in active states contributes to the mean. A reset invalidates
 * this interval, but the new counters are the baseline for the next one. */
static inline u16 active_mhz(const struct frequency_table *table, i64 *previous,
                             const i64 *now, int baseline) {
  double weighted = 0, active = 0;
  for (u32 i = 0; i < table->count; ++i) {
    if (previous[i] < 0 || now[i] < previous[i])
      baseline = 0;
    if (baseline) {
      double ticks = (double)(now[i] - previous[i]);
      weighted += ticks * table->mhz[i];
      active += ticks;
    }
    previous[i] = now[i];
  }
  return baseline && active ? (u16)(weighted / active + 0.5) : 0;
}
