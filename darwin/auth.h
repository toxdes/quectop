/* Ownership, modes and the service's readiness marks. */
#ifndef F_OFD_SETLK /* macOS 10.15, private in older SDKs */
#define F_OFD_SETLK 90
#define F_OFD_GETLK 92
#endif

static int regular_file(long fd, u32 *links) {
  struct stat info;
  if (fstat((int)fd, &info) < 0 || !S_ISREG(info.st_mode))
    return -1;
  if (links)
    *links = info.st_nlink;
  return info.st_mode;
}
/* Byte 1 identifies the loaded settings inode. Byte 0 marks readiness.
 * OFD locks survive unrelated closes and follow the settings descriptor. */
static int readiness(long fd, int query, int connected, int byte) {
  struct flock lock = {.l_start = byte, .l_len = 1, .l_whence = SEEK_SET,
                       .l_type = query ? F_WRLCK : connected ? F_RDLCK : F_UNLCK};
  long rc = fcntl((int)fd, query ? F_OFD_GETLK : F_OFD_SETLK, &lock);
  if (query || byte)
    check(rc, "cannot access readiness lock");
  return lock.l_type != F_UNLCK;
}
/* System keys are root-owned and readable by the dedicated service group. */
static int private_file(long fd) {
  struct stat info;
  if (fstat((int)fd, &info) < 0 || !S_ISREG(info.st_mode))
    return 0;
  if (managed_group)
    return info.st_nlink == 1 && !info.st_uid && info.st_gid == managed_group &&
           info.st_mode == 0100640;
  return !(info.st_mode & 077);
}
