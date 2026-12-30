/* Mounted-filesystem discovery and atomic capacity snapshots. */
/* Queried by path: an open fd would make umount fail with EBUSY. */
struct disk {
  u64 identity;
  char *source, *mount;
  u8 valid;
};
static struct disk *disks;
#ifdef __linux__
static void *disk_mapping;
static unsigned long disk_capacity, disk_mapping_bytes;
static u32 disk_count, disk_slots;
#else
static u32 disk_count;
#endif
static const char *disk_path;
static u64 disks_generated_ms, last_disk;
static u32 disk_refresh_ms = 600000;

#ifdef __APPLE__
#include "darwin/disks.h"
#elif defined(_WIN32)
#include "windows/disks.h"
#else
#include "linux/disks.h"
#endif
static void publish_disks(void) {
  long fd = temporary_output(live_directory_fd, "." DISKS_FILE ".tmp");
  check(fd, "cannot create filesystem snapshot");
  disks_generated_ms = clock_ns(0) / 1000000;
  u8 h[28] = {0};
  memcpy(h, "QUECTOPD", 8);
  store_le32(h + 8, QUECTOP_DISK_SCHEMA_VERSION);
  store_le64(h + 12, disks_generated_ms);
  store_le32(h + 20, disk_count);
  store_le32(h + 24, (u32)mounts_retry | ((u32)mounts_truncated << 1));
  write_all(fd, h, sizeof(h));
  u32 checksum = hash(h, sizeof(h));
  for (u32 i = 0; i < disk_count; ++i) {
    struct disk *d = &disks[i];
    struct fsinfo fs;
    d->valid = filesystem_info(d->mount, &fs) >= 0 &&
               fs.blocks && fs.bfree <= fs.blocks && fs.bavail <= fs.bfree &&
               fs.bsize > 0 && fs.blocks <= ~0ULL / (u64)fs.bsize;
    /* Lengths, capacity and inode bytes, then up to five 64-bit values. */
    u8 record[46];
    memset(record, 0, sizeof(record));
    u32 position = 0;
    put(record, &position, length(d->source), 16);
    put(record, &position, length(d->mount), 16);
    u64 values[3] = {0, 0, 0}, inodes[2] = {0, 0};
    int read_only = 0, inodes_valid = 0;
    if (d->valid) {
      values[0] = fs.blocks * (u64)fs.bsize / 1024;
      values[1] = (fs.blocks - fs.bfree) * (u64)fs.bsize / 1024;
      values[2] = fs.bavail * (u64)fs.bsize / 1024;
      read_only = (fs.flags & 1) != 0; /* ST_RDONLY */
      inodes_valid = fs.files && fs.ffree <= fs.files;
      if (inodes_valid) {
        inodes[0] = fs.files;
        inodes[1] = fs.files - fs.ffree;
      }
    }
    u32 bits = bits_needed(values[0]), inode_bits = bits_needed(inodes[0]);
    put(record, &position, d->valid | ((bits - 1) << 1) | ((u32)read_only << 7), 8);
    put(record, &position, (u32)inodes_valid | ((inode_bits - 1) << 1), 8);
    for (u32 k = 0; k < 3; ++k)
      put(record, &position, values[k], bits);
    if (inodes_valid)
      for (u32 k = 0; k < 2; ++k)
        put(record, &position, inodes[k], inode_bits);
    u32 record_bytes = (position + 7) / 8;
    write_all(fd, record, record_bytes);
    write_all(fd, d->source, length(d->source));
    write_all(fd, d->mount, length(d->mount));
    checksum = hash_more(hash_more(hash_more(checksum, record, record_bytes),
                                   d->source, length(d->source)),
                         d->mount, length(d->mount));
  }
  u8 footer[4];
  store_le32(footer, checksum);
  write_all(fd, footer, sizeof(footer));
  check(close_file(fd), "filesystem snapshot close failed");
  check_replaced(rename_file(live_directory_fd, "." DISKS_FILE ".tmp", DISKS_FILE),
        "filesystem snapshot rename failed");
  uplink_disks();
}

/* Capacities refresh on a timer; mount changes also rediscover filesystems. */
static void refresh_disks(u64 mono) {
  if (!last_disk || mono - last_disk >= (u64)disk_refresh_ms * 1000000) {
    publish_disks();
    last_disk = mono;
  }
}
static void rediscover_disks(void) {
  if (mounts_changed()) {
#ifdef __linux__
    discover_disks();
#endif
    publish_disks();
    last_disk = clock_ns(7);
  }
}
