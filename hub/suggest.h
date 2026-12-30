/* Only suggest a unique active address. */
static int candidate_ip(const u8 *ip) {
  return ip[0] && ip[0] != 127 && ip[0] < 224 &&
         !(ip[0] == 169 && ip[1] == 254);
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
