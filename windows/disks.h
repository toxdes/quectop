/* Fixed and RAM drives by letter. Removable and network drives need --disk, so
 * an empty card reader or a dead share never stalls sampling. */
static int mounts_retry, mounts_truncated;
struct fsinfo {
  u64 blocks, bfree, bavail, files, ffree; /* NTFS has no inode limit */
  long bsize, flags;
};
static int filesystem_info(const char *path, struct fsinfo *fs) {
  struct {
    u64 total, available, free; /* FILE_FS_FULL_SIZE_INFORMATION */
    u32 sectors, sector_bytes;
  } size = {0};
  IO_STATUS_BLOCK io;
  NTSTATUS s = -1;
  long fd = open_file(AT_CWD, path, FILE_READ_ATTRIBUTES | SYNCHRONIZE | DIRECTORY, 0);
  if (fd >= 0) {
    s = NtQueryVolumeInformationFile(NT_HANDLE(fd), &io, &size, sizeof(size),
                                     FileFsFullSizeInformation);
    close_file(fd);
  }
  *fs = (struct fsinfo){.blocks = size.total, .bfree = size.free, .bavail = size.available,
                        .bsize = (long)(size.sectors * size.sector_bytes)};
  return s;
}

/* Rebuilds the list only when drive letters come or go. */
static int mounts_changed(void) {
  static u32 previous;
  static struct disk list[26];
  static char text[26][4 + 128];
  if (disk_path) {
    if (disks)
      return 0;
    disks = list;
    list[0] = (struct disk){.mount = (char *)disk_path, .source = (char *)disk_path};
    disk_count = 1;
    return 1;
  }
  u32 present = GetLogicalDrives();
  int before = mounts_retry;
  mounts_retry = !present;
  if (mounts_retry)
    return !before;
  if (disks && !before && present == previous)
    return 0;
  previous = present;
  disks = list;
  disk_count = 0;
  for (u32 i = 0; i < 26; ++i) {
    WCHAR letter[4] = {(WCHAR)('A' + i), ':', '\\', 0}, device[128];
    UINT type = present >> i & 1 ? GetDriveTypeW(letter) : 0;
    letter[2] = 0;
    if ((type != DRIVE_FIXED && type != DRIVE_RAMDISK) ||
        !QueryDosDeviceW(letter, device, 128) || device[1] == '?') /* subst */
      continue;
    char *mount = text[disk_count], *source = mount + 4;
    mount[0] = (char)letter[0];
    mount[1] = ':';
    mount[2] = '\\';
    source[to_utf8(source, 127, device, wide_length(device))] = 0;
    list[disk_count++] = (struct disk){.mount = mount, .source = source};
  }
  return 1;
}
static void discover_disks(void) { mounts_changed(); }
