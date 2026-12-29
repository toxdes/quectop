/* The service control manager, or for --user a sign-in entry in the registry.
 * A registered service or entry means automatic startup. */
#define WIDE_NAME L"" PROGRAM_NAME
#define ACCOUNT L"NT SERVICE\\" PROGRAM_NAME
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define ADMIN(name) IMPORT(L"advapi32.dll", name)
#define SCM(name) IMPORT(L"sechost.dll", name) /* what a running service needs */
#define unprepared(m) ((m) == SYSTEM) /* every step repeats safely */
#define require_manager(m) ((void)(m))

static enum manager manager_for(int user) { return user ? USER : SYSTEM; }

/* Quotes this program's path; the arguments follow it. */
static void command_line(WCHAR *out, const WCHAR *arguments) {
  DWORD n = GetModuleFileNameW(0, out + 1, MAX_PATH);
  if (!n || n >= MAX_PATH)
    fail("cannot find this program's path");
  out[0] = out[n + 1] = '"';
  memcpy(out + n + 2, arguments, (wide_length(arguments) + 1) * sizeof(WCHAR));
}
static void owned_directory(const char *path, int mode) {
  long rc = make_directory_mode(AT_CWD, path, 0700);
  long fd = rc < 0 && rc != -17 ? rc : open_file(AT_CWD, path, DIR_FLAGS, 0);
  check(fd, "cannot create managed directory");
  /* Any account may create names in ProgramData. */
  if (access_of(fd).owner != ROOT_ID)
    fail("another account owns the managed directory; remove it first");
  check(set_mode(fd, mode), "cannot set permissions");
  release_fd(fd);
}
/* What a Linux package installs. Other accounts must not be able to replace
 * the program, and the service cannot read a user's own folders. */
static void prepare_system(void) {
  static const WCHAR allowed[] = L":\\program files\\";
  WCHAR line[MAX_PATH + 64];
  command_line(line, L"");
  if ((line[1] ^ *system_path(system_directory, "")) & ~32) /* any case */
    fail("move " PROGRAM_NAME ".exe to Program Files on the system drive first");
  for (u32 i = 0; allowed[i]; ++i)
    if ((line[i + 2] | (line[i + 2] >= 'A' && line[i + 2] <= 'Z' ? 32 : 0)) != allowed[i])
      fail("move " PROGRAM_NAME ".exe to a folder in Program Files first");
  owned_directory(SYSTEM_DIR, 0755);
  owned_directory(STATE_DIR, 0770);
}

static u32 service_status(SC_HANDLE service, DWORD *process) {
  SERVICE_STATUS_PROCESS status;
  DWORD bytes;
  if (!SCM(QueryServiceStatusEx)(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status,
                                 sizeof(status), &bytes))
    fail("cannot query the service");
  if (process)
    *process = status.dwProcessId;
  return status.dwCurrentState;
}
/* Waits out a pending change; returns the state it settles in. */
static u32 settled(SC_HANDLE service, u32 pending) {
  u32 state;
  for (u32 i = 0; (state = service_status(service, 0)) == pending; ++i) {
    if (i == 300)
      fail("service manager timed out; action may still be running");
    sleep_until(clock_ns(1) + 100000000);
  }
  return state;
}
static void create_service(SC_HANDLE manager) {
  WCHAR line[MAX_PATH + 64];
  command_line(line, L" run --managed");
  SC_HANDLE service = ADMIN(CreateServiceW)(
      manager, WIDE_NAME, WIDE_NAME, SERVICE_CHANGE_CONFIG | SERVICE_START | DELETE,
      SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, line, 0, 0, 0,
      ACCOUNT, 0);
  SC_ACTION restart = {SC_ACTION_RESTART, 5000};
  SERVICE_FAILURE_ACTIONSW failure = {.cActions = 1, .lpsaActions = &restart};
  SERVICE_REQUIRED_PRIVILEGES_INFOW privileges = {L"SeChangeNotifyPrivilege\0"};
  if (service &&
      ADMIN(ChangeServiceConfig2W)(service, SERVICE_CONFIG_FAILURE_ACTIONS, &failure) &&
      ADMIN(ChangeServiceConfig2W)(service, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO,
                                   &privileges))
    return;
  if (service) /* never leave it with more privileges */
    ADMIN(DeleteService)(service);
  fail("cannot register the service");
}
static int control_service(enum action action) {
  SC_HANDLE manager = SCM(OpenSCManagerW)(
      0, 0, SC_MANAGER_CONNECT | (action == ENABLE ? SC_MANAGER_CREATE_SERVICE : 0));
  if (!manager)
    fail("cannot reach the service manager");
  if (action == ENABLE) {
    create_service(manager);
    return 1;
  }
  SC_HANDLE service = SCM(OpenServiceW)(
      manager, WIDE_NAME,
      SERVICE_QUERY_STATUS | (action == START     ? SERVICE_START
                              : action == STOP    ? SERVICE_STOP
                              : action == DISABLE ? DELETE
                                                  : 0));
  if (!service) {
    if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST)
      fail("cannot open the service");
    return 0;
  }
  if (action == ENABLED)
    return 1;
  if (action == ACTIVE)
    return service_status(service, 0) != SERVICE_STOPPED;
  if (action == START)
    return ADMIN(StartServiceW)(service, 0, 0) &&
           settled(service, SERVICE_START_PENDING) == SERVICE_RUNNING;
  if (action == DISABLE) {
    if (!ADMIN(DeleteService)(service))
      fail("cannot remove the service");
    return 1;
  }
  SERVICE_STATUS status;
  DWORD id;
  service_status(service, &id);
  HANDLE process = id ? OpenProcess(SYNCHRONIZE, 0, id) : 0;
  if (ADMIN(ControlService)(service, SERVICE_CONTROL_STOP, &status) &&
      settled(service, SERVICE_STOP_PENDING) != SERVICE_STOPPED)
    fail("service did not stop");
  if (process) /* its files stay locked until it exits */
    WaitForSingleObject(process, 30000);
  return 1;
}

/* The user's process waits on this event; the name exists while it runs. */
static HANDLE stop_event(int create) {
  WCHAR name[128] = L"Global\\" PROGRAM_NAME "-";
  UNICODE_STRING text = {0, sizeof(name) - 64, name + wide_length(name)};
  if (RtlConvertSidToUnicodeString(&text, (void *)token_user(), 0) < 0)
    fail("cannot name the stop event");
  return create ? CreateEventW(0, 0, 0, name) : OpenEventW(EVENT_MODIFY_STATE, 0, name);
}
static int control_user(enum action action) {
  WCHAR line[MAX_PATH + 64];
  HANDLE event;
  command_line(line, L" run --managed-user");
  if (action == ENABLED)
    return !ADMIN(RegGetValueW)(HKEY_CURRENT_USER, RUN_KEY, WIDE_NAME, RRF_RT_REG_SZ, 0, 0, 0);
  if (action == ENABLE || action == DISABLE) {
    if (action == ENABLE
            ? ADMIN(RegSetKeyValueW)(HKEY_CURRENT_USER, RUN_KEY, WIDE_NAME, REG_SZ, line,
                                     (wide_length(line) + 1) * sizeof(WCHAR))
            : ADMIN(RegDeleteKeyValueW)(HKEY_CURRENT_USER, RUN_KEY, WIDE_NAME))
      fail("cannot change the sign-in entry");
    return 1;
  }
  if (action == START) {
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(0, line, 0, 0, 0, DETACHED_PROCESS, 0, 0, &startup, &process))
      return 0;
    /* It holds the event once started; a failed start exits first. */
    while (!(event = stop_event(0)) && WaitForSingleObject(process.hProcess, 20)) {
    }
    return event != 0;
  }
  for (u32 i = 0; (event = stop_event(0)); ++i) {
    if (action == STOP)
      SetEvent(event);
    CloseHandle(event); /* an open handle would keep the name */
    if (action == ACTIVE)
      return 1;
    if (i == 300)
      fail("service did not stop");
    sleep_until(clock_ns(1) + 100000000);
  }
  return action == STOP;
}
static int control(enum manager m, enum action action, char **env) {
  int (*act)(enum action) = m == USER ? control_user : control_service;
  (void)env;
  if (action == PREPARE) {
    prepare_system();
    return 1;
  }
  if (action == RESTART_RUNNING && !act(ACTIVE))
    return 1;
  if (action != RESTART && action != RESTART_RUNNING)
    return act(action);
  act(STOP);
  return act(START);
}

/* Handlers run on other threads. */
static void settle(void) {
#if !HUB_CLI
  AcquireSRWLockExclusive(&busy);
  flush_pending();
#endif
}
static SERVICE_STATUS_HANDLE service_handle;
static void report(DWORD state) {
  SERVICE_STATUS status = {SERVICE_WIN32_OWN_PROCESS, state,
                           SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN, 0, 0, 0, 0};
  SCM(SetServiceStatus)(service_handle, &status);
}
static DWORD WINAPI on_control(DWORD code, DWORD type, void *data, void *context) {
  (void)type, (void)data, (void)context;
  if (code != SERVICE_CONTROL_STOP && code != SERVICE_CONTROL_SHUTDOWN)
    return code == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
  settle();
  report(SERVICE_STOPPED);
  finish(0);
}
static DWORD WINAPI on_stop_event(void *event) {
  WaitForSingleObject(event, INFINITE);
  settle();
  finish(0);
}
static void managed_run(int user, char **env) __attribute__((noinline, noreturn));
static char **service_env;
static void WINAPI service_main(DWORD argc, WCHAR **argv) {
  (void)argc, (void)argv;
  service_handle = SCM(RegisterServiceCtrlHandlerExW)(WIDE_NAME, on_control, 0);
  if (!service_handle)
    fail("cannot register with the service manager");
  report(SERVICE_RUNNING);
  managed_run(0, service_env);
}
static void run_managed(int user, char **env) __attribute__((noreturn));
static void run_managed(int user, char **env) {
  FreeConsole(); /* a console opened for the sign-in entry would stay visible */
  for (DWORD i = 0; i < 3; ++i) /* errors now go to the event log */
    SetStdHandle(STD_INPUT_HANDLE - i, 0);
  if (user) {
    HANDLE event = stop_event(1);
    if (!event || GetLastError() == ERROR_ALREADY_EXISTS)
      fail("already running");
    CreateThread(0, 65536, on_stop_event, event, STACK_SIZE_PARAM_IS_A_RESERVATION, 0);
    managed_run(1, env);
  }
  SERVICE_TABLE_ENTRYW table[] = {{WIDE_NAME, service_main}, {0, 0}};
  service_env = env;
  SCM(StartServiceCtrlDispatcherW)(table);
  fail("only the service manager can start a managed run");
}
