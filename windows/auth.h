/* Access lists stand in for owners and modes, so shared checks read the same
 * on every platform. SYSTEM and Administrators count as root, the service's
 * own account as its group and any other account as others. */
struct sid {
  u8 revision, count, authority[6];
  u32 part[6];
};
/* The accounts NT SERVICE\quectop and NT SERVICE\quectop-hub: Windows derives
 * them from the SHA-1 of the upper-case service name. */
static const struct sid service_account = {1, 6, {0, 0, 0, 0, 0, 5}, {80,
#define FOR_HUB (sizeof(PROGRAM_NAME) == sizeof("quectop-hub"))
    FOR_HUB ? 3603852992 : 1586502009, FOR_HUB ? 2238642349 : 3314244854,
    FOR_HUB ? 238429732 : 3089412119, FOR_HUB ? 1628158039 : 3612566417,
    FOR_HUB ? 3429258708 : 3550441110}};
static const struct sid local_system = {1, 1, {0, 0, 0, 0, 0, 5}, {18}},
                        administrators = {1, 2, {0, 0, 0, 0, 0, 5}, {32, 544}},
                        local_users = {1, 2, {0, 0, 0, 0, 0, 5}, {32, 545}},
                        owner_rights = {1, 1, {0, 0, 0, 0, 0, 3}, {4}};
enum { ROOT_ID, USER_ID, SERVICE_ID, OTHER_ID };

static const void *token_user(void) {
  static _Alignas(8) u8 user[128];
  HANDLE token;
  ULONG bytes;
  if (!*(void **)user) {
    if (NtOpenProcessToken(THIS_PROCESS, TOKEN_QUERY, &token) < 0 ||
        NtQueryInformationToken(token, 1 /* TokenUser */, user, sizeof(user), &bytes) < 0)
      fail("cannot read this account");
    NtClose(token);
  }
  return *(void **)user;
}
static u32 identify(const void *sid) {
  return RtlEqualSid(sid, &local_system) || RtlEqualSid(sid, &administrators) ? ROOT_ID
         : RtlEqualSid(sid, &service_account)                                 ? SERVICE_ID
         : RtlEqualSid(sid, token_user())                                     ? USER_ID
                                                                              : OTHER_ID;
}
/* 0 with administrator rights, as for root. */
static u32 uid(void) {
  __typeof__(&CheckTokenMembership) is_member =
      (void *)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CheckTokenMembership");
  BOOL member = 0;
  if (!is_member || !is_member(0, (void *)&administrators, &member))
    fail("cannot read this account");
  return member ? ROOT_ID : identify(token_user());
}

struct access {
  u32 owner, mode;
};
static struct access access_of(long fd) {
  enum {
    WRITES = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_DELETE_CHILD |
             FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER
  };
  _Alignas(8) u8 security[2048];
  const SECURITY_DESCRIPTOR_RELATIVE *d = (const void *)security;
  ULONG bytes;
  if (NtQuerySecurityObject(NT_HANDLE(fd),
                            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                            security, sizeof(security), &bytes) < 0 || !d->Owner)
    fail("cannot verify file ownership");
  FILE_STANDARD_INFORMATION facts = file_facts(fd);
  struct access a = {identify(security + d->Owner), 0600};
  if (!d->Dacl)
    a.mode = 0666;
  const ACL *list = (const void *)(security + d->Dacl);
  const u8 *entry = (const u8 *)(list + 1);
  for (u32 i = 0; d->Dacl && i < list->AceCount;
       ++i, entry += ((const ACE_HEADER *)entry)->AceSize) {
    const ACCESS_ALLOWED_ACE *ace = (const void *)entry;
    if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE ||
        ace->Header.AceFlags & INHERIT_ONLY_ACE)
      continue;
    u32 who = OTHER_ID, rights = 6; /* unusual entries count as open */
    if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE) {
      who = RtlEqualSid(&ace->SidStart, &owner_rights) ? a.owner : identify(&ace->SidStart);
      rights = (ace->Mask & (FILE_READ_DATA | GENERIC_READ | GENERIC_ALL) ? 4 : 0) |
               (ace->Mask & (WRITES | GENERIC_WRITE | GENERIC_ALL) ? 2 : 0);
    }
    if (who != ROOT_ID && who != USER_ID && who != a.owner)
      a.mode |= rights << (who == SERVICE_ID ? 3 : 0);
  }
  if (facts.Directory)
    a.mode |= 040000 | (a.mode & 0444) >> 2;
  else
    a.mode |= 0100000;
  return a;
}

static void grant(ACL *list, const void *sid, u32 mask, int inherit) {
  ACCESS_ALLOWED_ACE *ace = (void *)((u8 *)list + list->AclSize);
  u32 bytes = 8 + 4 * ((const struct sid *)sid)->count;
  ace->Header = (ACE_HEADER){ACCESS_ALLOWED_ACE_TYPE,
                             inherit ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0,
                             (WORD)(8 + bytes)};
  ace->Mask = mask;
  memcpy(&ace->SidStart, sid, bytes);
  list->AclSize += ace->Header.AceSize;
  ++list->AceCount;
}
struct security {
  SECURITY_DESCRIPTOR descriptor;
  _Alignas(8) u8 list[256];
};
/* A list for this mode that ignores the parent directory's. Files created in
 * the directory get its entries for the owner and a writing group. */
static void set_security(struct security *s, int mode) {
  enum { READS = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE };
  ACL *list = (void *)s->list;
  int directory = mode & 0100;
  *list = (ACL){ACL_REVISION, 0, sizeof(ACL), 0, 0};
  grant(list, &local_system, FILE_ALL_ACCESS, directory);
  grant(list, &administrators, FILE_ALL_ACCESS, directory);
  if (uid())
    grant(list, token_user(), FILE_ALL_ACCESS, directory);
  if (mode & 040)
    grant(list, &service_account,
          mode & 020 ? READS | FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD : READS,
          directory && mode & 020);
  if (mode & 4)
    grant(list, &local_users, READS, 0);
  s->descriptor = (SECURITY_DESCRIPTOR){
      .Revision = 1, .Control = SE_DACL_PRESENT | SE_DACL_PROTECTED, .Dacl = list};
}
static long make_directory_mode(long dir, const char *name, int mode) {
  struct security s;
  set_security(&s, mode);
  long fd = nt_create(dir, name, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_CREATE,
                      FILE_DIRECTORY_FILE, &s.descriptor);
  return fd < 0 ? fd : close_file(fd);
}
/* Reopens the file by its handle, for the right to change its list. */
static inline long set_mode(long fd, int mode) {
  struct security s;
  if (uid()) /* the user's own directory already keeps others out */
    return 0;
  set_security(&s, mode);
  long target = nt_create(fd, "", WRITE_DAC | SYNCHRONIZE, FILE_OPEN, 0, 0);
  if (target < 0)
    return target;
  long result = nt_result(NtSetSecurityObject(
      NT_HANDLE(target), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
      &s.descriptor));
  close_file(target);
  return result;
}

static int regular_file(long fd, u32 *links) {
  FILE_STANDARD_INFORMATION info = file_facts(fd);
  if (info.EndOfFile.QuadPart < 0 || info.Directory)
    return -1;
  if (links)
    *links = info.NumberOfLinks;
  return 0;
}
static int private_file(long fd) {
  u32 links;
  if (regular_file(fd, &links) < 0)
    return 0;
  struct access a = access_of(fd);
  if (!managed_group)
    return !(a.mode & 077);
  /* The hub's service writes its own device registry. */
  return links == 1 && (a.owner == ROOT_ID || a.owner == SERVICE_ID) && !(a.mode & 037);
}

/* Byte 1 identifies the loaded settings file. Byte 0 marks readiness. */
static int readiness(long fd, int query, int connected, int byte) {
  HANDLE file = NT_HANDLE(fd);
  OVERLAPPED *at = LOCK_BYTE(1 + (u32)byte);
  if (query) { /* an exclusive lock fails while the service holds its own */
    if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, at))
      return 1;
    UnlockFileEx(file, 0, 1, 0, at);
    return 0;
  }
  UnlockFileEx(file, 0, 1, 0, at); /* shared locks would stack */
  if (connected && !LockFileEx(file, 0, 0, 1, 0, at))
    fail("cannot access readiness lock");
  return connected;
}
