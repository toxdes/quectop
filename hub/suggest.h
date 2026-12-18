/* Linux SIOCGIFCONF returns one ifreq per IPv4 address. Only suggest a
 * unique active address. A truncated list cannot establish uniqueness. */
static int candidate_ip(const u8 *ip) {
  return ip[0] && ip[0] != 127 && ip[0] < 224 &&
         !(ip[0] == 169 && ip[1] == 254);
}

static int unique_address(long fd, u8 *address) {
  struct iface {
    char name[16];
    union {
      u8 addr[16]; /* sockaddr_in */
      u16 flags;
      long padding[sizeof(long) == 8 ? 3 : 4];
    } value;
  } rows[32];
  struct {
    int bytes;
    struct iface *rows;
  } list = {sizeof(rows), rows};
  if (call4(A_ioctl, fd, 0x8912, (long)&list, 0) < 0 ||
      (u32)list.bytes >= sizeof(rows))
    return 0;
  int found = 0;
  for (u32 i = 0; i < list.bytes / sizeof(*rows); i++) {
    struct iface flags = rows[i];
    const u8 *ip = rows[i].value.addr + 4;
    if (!candidate_ip(ip))
      continue;
    if (call4(A_ioctl, fd, 0x8913, (long)&flags, 0) < 0)
      return 0;
    if (!(flags.value.flags & 1) || (flags.value.flags & 8))
      continue;
    if (found && load_le32(address) != load_le32(ip))
      return 0;
    memcpy(address, ip, 4);
    found = 1;
  }
  return found;
}

static long settings_dir = -1;
static struct endpoint probe_bind;
static void suggest_address(long socket, char *out) {
  for (int saved = 0; saved < 2; saved++) {
    long fd = regular_at(saved ? registry_dir : settings_dir,
                         saved ? ".last-address" : "address");
    if (fd < 0)
      continue;
    long n = try_read_text(fd, out, 264);
    release_fd(fd);
    if (n > 0 && valid_address(out))
      return;
    *out = 0;
  }
  struct endpoint ep = probe_bind;
  if (ep.family == IPV6) { /* [::] takes IPv4 too; suggest only IPv4 */
    if (!unspecified(&ep))
      return;
    ep.family = 2;
  }
  if (!load_le32(ep.address) && !unique_address(socket, ep.address))
    return;
  if (!candidate_ip(ep.address))
    return;
  for (int i = 0; i < 4; i++) {
    out = decimal(out, ep.address[i]);
    *out++ = i == 3 ? ':' : '.';
  }
  *decimal(out, (ep.port >> 8) | ((ep.port & 255) << 8)) = 0;
}
