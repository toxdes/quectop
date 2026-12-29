/* Device key lines: "ID HEX", HEX being KEY_BYTES of key, as in the hub's
 * --keys file and a probe's --key-file. The key is the Noise PSK (noise.h). */
#define KEY_BYTES 32

static long managed_fd = -1;
static u32 managed_group;

#ifdef __APPLE__
#include "darwin/auth.h"
#elif defined(_WIN32)
#include "windows/auth.h"
#else
static int regular_file(long fd, u32 *links) {
  u8 info[256]; /* struct statx */
  u32 mask = links ? 7 : 3; /* STATX_TYPE | STATX_MODE [| STATX_NLINK] */
  if (call6(N_statx, fd, (long)"", 0x1000 /* AT_EMPTY_PATH */,
            mask, (long)info, 0) < 0 || (info[0] & mask) != mask)
    return -1;
  int mode = info[28] | info[29] << 8;
  if (links)
    *links = load_le32(info + 16);
  return (mode & 0170000) == 0100000 ? mode : -1;
}

/* Byte 1 identifies the loaded settings inode. Byte 0 marks readiness.
 * OFD locks survive unrelated closes and follow the settings descriptor. */
static int readiness(long fd, int query, int connected, int byte) {
#if defined(__arm__)
  enum { fcntl_nr = 221, get = 36, set = 37 };
#elif defined(__aarch64__)
  enum { fcntl_nr = 25, get = 36, set = 37 };
#else
  enum { fcntl_nr = 72, get = 36, set = 37 };
#endif
  struct {
    i16 type, whence;
    i64 start, len;
    int pid;
  } lock = {.type = query ? 1 : connected ? 0 : 2, .start = byte, .len = 1};
  long rc = call4(fcntl_nr, fd, query ? get : set, (long)&lock, 0);
  if (query || byte)
    check(rc, "cannot access readiness lock");
  return lock.type != 2;
}
/* System keys are root-owned and readable by the dedicated service group. */
static int private_file(long fd) {
  if (managed_group) {
    u8 info[256];
    return call6(N_statx, fd, (long)"", 0x1000, 31, (long)info, 0) >= 0 &&
           (info[0] & 31) == 31 && load_le32(info + 16) == 1 &&
           !load_le32(info + 20) && load_le32(info + 24) == managed_group &&
           (info[28] | info[29] << 8) == 0100640;
  }
  int mode = regular_file(fd, 0);
  return mode >= 0 && !(mode & 077);
}
#endif
static void mark_ready(int ready) {
  if (managed_fd >= 0)
    readiness(managed_fd, 0, ready, 0);
}

static int hex_digit(char c) {
  return c >= '0' && c <= '9'                     ? c - '0'
         : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10
                                                  : -1;
}
/* "ID HEX" with nothing else but a '#' comment; 0 when malformed. */
static int parse_key_line(const char *line, u32 bytes, const char **id,
                          u32 *id_bytes, u8 *key) {
  u32 at = 0;
  const char *hex;
  *id_bytes = word(line, bytes, &at, id);
  if (!valid_id(*id, *id_bytes) || word(line, bytes, &at, &hex) != 2 * KEY_BYTES)
    return 0;
  for (u32 i = 0; i < KEY_BYTES; ++i) {
    int high = hex_digit(hex[2 * i]), low = hex_digit(hex[2 * i + 1]);
    if (high < 0 || low < 0)
      return 0;
    key[i] = (u8)(high << 4 | low);
  }
  const char *rest;
  return !word(line, bytes, &at, &rest);
}

static void as_hex(char *out, const u8 *bytes) {
  const char *digits = "0123456789abcdef";
  for (int i = 0; i < 32; i++) {
    out[2 * i] = digits[bytes[i] >> 4];
    out[2 * i + 1] = digits[bytes[i] & 15];
  }
  out[64] = 0;
}
static int from_hex(u8 *out, const char *s) {
  for (int i = 0; i < 32; i++) {
    int a = hex_digit(s[2 * i]), b = hex_digit(s[2 * i + 1]);
    if (a < 0 || b < 0)
      return 0;
    out[i] = (u8)(a * 16 + b);
  }
  return 1;
}
