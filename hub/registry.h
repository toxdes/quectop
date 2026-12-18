/* Isolate service-writable credentials from the administrator's verifier. */
static long registry_dir = -1;
static int registry_private(long fd) {
  u32 links;
  int mode = regular_file(fd, &links);
  return mode >= 0 && links == 1 && ((mode & 0777) == 0600 || private_file(fd));
}

/* Pending rows start with !<eight hex digits of Unix expiry> and a space.
 * The prefix deliberately makes them invalid ordinary device keys. */
#define INVITE_PREFIX 10u
static u32 invite_expiry(const char *line, u32 n) {
  if (n < INVITE_PREFIX || line[0] != '!' || line[9] != ' ')
    return 0;
  u32 value = 0;
  for (int i = 1; i <= 8; i++) {
    int digit = hex_digit(line[i]);
    if (digit < 0)
      return 0;
    value = value * 16 + (u32)digit;
  }
  return value;
}
static int invite_valid(u32 expiry) {
  u64 now = clock_ns(0) / 1000000000ULL;
  return now < expiry && expiry <= now + 600;
}
static void invite_prefix(char *p) {
  u32 expiry = (u32)(clock_ns(0) / 1000000000ULL) + 600;
  p[0] = '!';
  for (int i = 8; i; --i, expiry >>= 4)
    p[i] = "0123456789abcdef"[expiry & 15];
  p[9] = ' ';
  p[10] = 0;
}
