#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>

/* SMJobCopyDictionary is deprecated. Resolve it only for --services. */
static CFDictionaryRef (*copy_job)(CFStringRef, CFStringRef);
static const CFStringRef *user_domain, *system_domain;

static void service_detect(char **env) {
  (void)env;
  void *lib = dlopen("/System/Library/Frameworks/ServiceManagement.framework/ServiceManagement",
                     RTLD_LAZY | RTLD_LOCAL);
  if (!lib)
    return;
  copy_job = dlsym(lib, "SMJobCopyDictionary");
  user_domain = dlsym(lib, "kSMDomainUserLaunchd");
  system_domain = dlsym(lib, "kSMDomainSystemLaunchd");
}

/* Keep the domain on the wire. Linux unit names cannot contain a slash. */
static u32 service_name_size(const char *s, u32 n) {
  u32 start = prefix(s, "user/") ? 5 : prefix(s, "system/") ? 7 : 0;
  if (!start || start >= n || n > 255)
    fail("--services expects user/LABEL or system/LABEL (up to 255 bytes)");
  for (u32 i = start; i < n; ++i)
    if (s[i] < '!' || s[i] > '~' || s[i] == '/')
      fail("invalid launchd label");
  return n;
}

static int job_number(CFDictionaryRef job, CFStringRef key, int *number) {
  CFTypeRef value = CFDictionaryGetValue(job, key);
  return value && CFGetTypeID(value) == CFNumberGetTypeID() &&
         CFNumberGetValue(value, kCFNumberIntType, number);
}

/* Sums the job's process and its descendants, as a cgroup does on Linux.
 * macOS shows a process's memory and CPU time only to its owner. */
static int observe_processes(int pid, u64 *start, struct service_observation *row) {
  int pids[256] = {pid}, n = 1, room = sizeof(pids) / sizeof(*pids);
  u64 ticks = 0, resident = 0;
  for (int i = 0; i < n; ++i) {
    struct proc_taskallinfo info;
    if (clock_ns(1) >= service_deadline)
      return 0;
    if (proc_pidinfo(pids[i], PROC_PIDTASKALLINFO, 0, &info, sizeof(info)) != sizeof(info)) {
      if (i && errno == ESRCH)
        continue; /* exited since it was listed */
      return 0;
    }
    if (!i)
      *start = info.pbsd.pbi_start_tvsec * 1000000ULL + info.pbsd.pbi_start_tvusec;
    ticks += info.ptinfo.pti_total_user + info.ptinfo.pti_total_system;
    resident += info.ptinfo.pti_resident_size;
    int children = proc_listchildpids(pids[i], pids + n, (room - n) * (int)sizeof(*pids));
    if (children > 0)
      n += children;
    if (n >= room)
      return 0;
  }
  mach_timebase_info_data_t base;
  mach_timebase_info(&base);
  row->cpu_usec = ticks * base.numer / base.denom / 1000;
  row->cpu_valid = 1;
  row->mapped[SERVICE_RSS] = resident / 1024;
  row->mapped_valid = 1 << SERVICE_RSS;
  return 1;
}

static void observe_launchd(const char *name, struct service_observation *row) {
  int system_job = name[0] == 's';
  const CFStringRef *domain = system_job ? system_domain : user_domain;
  if (!copy_job || !domain || !*domain)
    return;
  CFStringRef label = CFStringCreateWithCString(NULL, name + (system_job ? 7 : 5),
                                                kCFStringEncodingASCII);
  if (!label)
    return;
  CFDictionaryRef job = copy_job(*domain, label);
  CFRelease(label);
  if (!job)
    return;
  int pid, status;
  if (!job_number(job, CFSTR("PID"), &pid) || pid <= 0) {
    row->flags = job_number(job, CFSTR("LastExitStatus"), &status) && status
                     ? SERVICE_FAILED : SERVICE_INACTIVE;
    CFRelease(job);
    return;
  }
  CFRelease(job);
  row->flags = SERVICE_ACTIVE;
  if (clock_ns(1) >= service_deadline)
    return;
  u64 start;
  if (!observe_processes(pid, &start, row)) {
    /* A system daemon can expose its start time without granting task access. */
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    struct kinfo_proc proc;
    size_t bytes = sizeof(proc);
    if (clock_ns(1) >= service_deadline ||
        sysctl(mib, 4, &proc, &bytes, NULL, 0) || bytes != sizeof(proc) ||
        proc.kp_proc.p_pid != pid)
      return;
    struct timeval born = proc.kp_proc.p_starttime;
    start = born.tv_sec * 1000000ULL + born.tv_usec;
  }
  u64 now = clock_ns(0) / 1000;
  if (start && start <= now) {
    row->uptime = (now - start) / 1000000;
    row->flags |= SERVICE_HAS_UPTIME | SERVICE_PROCESS_AGE;
  }
}
