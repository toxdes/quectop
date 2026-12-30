#include <sys/mount.h>

static int mounts_retry, mounts_truncated;
static u32 disk_limit;
struct fsinfo {
  u64 blocks, bfree, bavail, files, ffree;
  long bsize, flags;
};
static int filesystem_info(const char *path, struct fsinfo *fs) {
  struct statfs st;
  if (statfs(path, &st) < 0 || !equal(path, st.f_mntonname))
    return -1;
  /* APFS allocates inodes on demand, so its totals are not a limit. */
  *fs = (struct fsinfo){.blocks = st.f_blocks, .bfree = st.f_bfree, .bavail = st.f_bavail,
                        .bsize = st.f_bsize, .flags = st.f_flags & MNT_RDONLY};
  return 0;
}

/* getmntinfo owns the names until the next call. Refresh every pointer,
 * even when the mount list hasn't changed. */
static int mounts_changed(void) {
  static u32 previous;
  struct statfs *mounts;
  int count = getmntinfo(&mounts, MNT_NOWAIT);
  u32 before = disk_count, digest = 2166136261U;
  int retry = mounts_retry;
  disk_count = 0;
  mounts_retry = count <= 0;
  for (int i = 0; i < count; ++i) {
    struct statfs *st = &mounts[i];
    char *mount = st->f_mntonname, *source = st->f_mntfromname;
    /* A user's FUSE daemon could hold statfs forever. */
    if (!(st->f_flags & MNT_LOCAL) || !prefix(source, "/dev/") ||
        strstr(st->f_fstypename, "fuse"))
      continue;
    /* Skip the system volume group's auxiliary mounts, including Data. */
    if (disk_path ? !equal(disk_path, mount)
                  : prefix(mount, "/System/Volumes/") || (st->f_flags & MNT_DONTBROWSE))
      continue;
    if (disk_count == disk_limit) {
      u32 limit = disk_limit ? 2 * disk_limit : 8;
      void *p = realloc(disks, limit * sizeof(*disks));
      if (!p)
        fail("cannot allocate mounted-filesystem storage");
      disk_limit = limit;
      disks = p;
    }
    disks[disk_count++] = (struct disk){.mount = mount, .source = source};
    digest = hash_more(digest, mount, strlen(mount) + 1);
    digest = hash_more(digest, source, strlen(source) + 1);
  }
  int changed = previous != digest || before != disk_count || retry != mounts_retry;
  previous = digest;
  return changed;
}
static void discover_disks(void) { mounts_changed(); }
