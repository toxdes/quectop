static char *field_token(char **line) {
  char *p = *line;
  while (*p == ' ' || *p == '\t')
    ++p;
  if (!*p)
    return 0;
  char *start = p;
  while (*p && *p != ' ' && *p != '\t')
    ++p;
  if (*p)
    *p++ = 0;
  *line = p;
  return start;
}
static void unescape_mount(char *s) {
  char *dest = s;
  while (*s) {
    if (*s == '\\' && s[1] >= '0' && s[1] <= '7' && s[2] >= '0' &&
        s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
      *dest++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + s[3] - '0');
      s += 4;
    } else
      *dest++ = *s++;
  }
  *dest = 0;
}
static int local_mount(char *line, char **source, char **mount) {
  *source = field_token(&line);
  *mount = field_token(&line);
  char *type = field_token(&line);
  /* A user's FUSE daemon could hold statfs forever; fuseblk needs root. */
  if (!*source || !*mount || !type || equal(type, "fuse") ||
      prefix(type, "fuse.") ||
      (!prefix(*source, "/dev/") && !equal(type, "zfs")))
    return 0;
  unescape_mount(*source);
  unescape_mount(*mount);
  return !disk_path || equal(disk_path, *mount);
}
static unsigned long measure_disks(u32 *slots) {
  *slots = 0;
  unsigned long bytes = 0;
  stream_rewind(mounts_fd);
  const char *line;
  while ((line = stream_line())) {
    char *source, *mount;
    if (local_mount((char *)line, &source, &mount)) {
      bytes += sizeof(struct disk) + length(source) + length(mount) + 2;
      if (++*slots > 65535)
        fail("too many mounted filesystems");
    }
  }
  return bytes;
}
static int mounts_retry;
static void discover_disks(void) {
  u32 slots;
  mounts_truncated = 0;
  unsigned long wanted = measure_disks(&slots);
  disk_count = 0;
  if (wanted > disk_capacity) {
    long mapped = map_memory((long)wanted);
    check_mapping(mapped, "cannot resize mounted-filesystem storage");
    if (disk_mapping)
      call4(N_unmap, (long)disk_mapping, (long)disk_mapping_bytes, 0, 0);
    disks = disk_mapping = (void *)mapped;
    disk_capacity = disk_mapping_bytes = wanted;
  }
  disk_slots = slots;
  char *names = (char *)(disks + slots), *end = (char *)disks + disk_capacity;
  stream_rewind(mounts_fd);
  const char *line;
  mounts_retry = 0;
  while ((line = stream_line())) {
    char *source, *mount;
    if (!local_mount((char *)line, &source, &mount))
      continue;
    unsigned long source_bytes = length(source) + 1,
                  mount_bytes = length(mount) + 1;
    if (disk_count == slots ||
        (unsigned long)(end - names) < source_bytes + mount_bytes) {
      mounts_retry = 1;
      continue;
    }
    struct fsinfo fs;
    int ok = filesystem_info(mount, &fs) >= 0;
    u64 identity = ok ? (u64)(u32)fs.fsid[0] | ((u64)(u32)fs.fsid[1] << 32) : 0;
    int duplicate = 0;
    for (u32 i = 0; i < disk_count; ++i)
      if ((identity && disks[i].identity == identity) ||
          equal(disks[i].source, source))
        duplicate = 1;
    if (duplicate)
      continue;
    struct disk *d = &disks[disk_count++];
    memset(d, 0, sizeof(*d));
    d->identity = identity;
    d->source = names;
    memcpy(names, source, source_bytes);
    names += source_bytes;
    d->mount = names;
    memcpy(names, mount, mount_bytes);
    names += mount_bytes;
  }
}
static int mounts_changed(void) {
  struct {
    int fd;
    short events, revents;
  } descriptor = {(int)mounts_fd, 2, 0};
  struct timespec zero = {0, 0};
  long result = call6(N_ppoll, (long)&descriptor, 1, (long)&zero, 0, 8, 0);
  return mounts_retry || result < 0 || (descriptor.revents & 10);
}
