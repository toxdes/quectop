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
