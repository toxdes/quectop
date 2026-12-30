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
#include "linux/auth.h"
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
