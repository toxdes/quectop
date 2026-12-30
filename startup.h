/* Command-line help. */
#ifdef __APPLE__
#define STATE_TEXT "/Library/Application Support/quectop-managed"
#elif defined(_WIN32)
#define STATE_TEXT "%ProgramData%\\quectop-managed"
#else
#define STATE_TEXT "/var/lib/quectop-managed"
#endif
static void help(void) {
  const char s[] =
#ifdef __APPLE__
      "quectop " QUECTOP_VERSION ": resource monitor probe for macOS\n"
#elif defined(_WIN32)
      "quectop " QUECTOP_VERSION ": resource monitor probe for Windows\n"
#else
      "quectop " QUECTOP_VERSION ": resource monitor probe for Linux ("
#if defined(__arm__)
      "ARMv6"
#else
      "ARM64/x86-64"
#endif
      ")\n"
#endif
      "Usage: quectop [status|up|down|set|run] [options]\n"
      "  up starts the service at boot and now; down stops and disables it.\n"
      "  set updates saved options. run stays in the foreground.\n"
      "  Use up --token TOKEN within 10 minutes, or up --stdin for piped input.\n"
      "  Use --user for your user service.\n"
      "\n"
      "  Managed data: " STATE_TEXT ". Import an existing key with up\n"
      "  --hub HOST:PORT --key-file /absolute/path. --quiet hides summaries.\n"
      "Foreground options and defaults:\n"
      "  --data-dir DIR       Data directory, created if missing\n"
#ifdef _WIN32
      "                       (default: %LOCALAPPDATA%\\quectop\\data)\n"
#else
      "                       (default: $HOME/.local/state/quectop)\n"
#endif
      "  --live-dir DIR       Directory for the live and capacity snapshots. A\n"
      "                       RAM-backed directory reduces storage writes.\n"
      "                       (default: the data directory)\n"
      "  --interval-ms N      Sampling period, 100-3600000 (default: 5000)\n"
      "  --publish-ms N       Live snapshot period, 100-3600000 (default: 30000)\n"
      "  --points N           Windows per history range, 16-10000 (default: 1000)\n"
      "  --disk-refresh-ms N  Filesystem capacity period, 1000-3600000\n"
      "                       (default: 600000)\n"
#ifdef _WIN32
      "  --disk PATH          Report this drive or folder only (default: fixed\n"
      "                       drives)\n"
#else
      "  --disk PATH          Report the capacity of this mount point only\n"
#endif
#ifdef __linux__
      "  --thermal PATH       Temperature sensor in millidegrees Celsius\n"
      "                       (default: a CPU sensor, else thermal_zone0)\n"
#endif
      "  --interface IF       Track only interface IF\n"
#ifdef __APPLE__
      "                       (default: Ethernet and Wi-Fi interfaces)\n"
      "  --drive NAME         Track only drive NAME, such as disk0, for disk I/O\n"
      "                       (default: fixed physical disks)\n"
      "  --services LIST      Comma-separated user/LABEL or system/LABEL jobs\n"
#elif defined(_WIN32)
      "                       (default: adapters with a physical connector)\n"
      "  --drive NAME         Track only drive NAME, such as disk0, for disk I/O\n"
      "                       (default: fixed physical disks)\n"
      "  --services LIST      Comma-separated service names, not display names\n"
#else
      "                       (default: device-backed interfaces)\n"
      "  --drive NAME         Track only drive NAME for disk I/O\n"
      "                       (default: internal whole disks)\n"
      "  --services LIST      Comma-separated system services to report\n"
#endif
      "  --hub HOST:PORT      Stream data to quectop-hub\n"
      "  --key-file FILE      Private NAME HEX key file (with --hub)\n"
      "  -v, --version        Print the version and exit\n"
      "  --help               Print this help and exit\n"
      "\n"
      "Files: " LIVE_FILE ", " DISKS_FILE ", and 1h/1d/7d/30d/90d/180d/365d"
      HISTORY_SUFFIX ".\n"
      "Sampling does not call fsync. On power loss, recent data can be lost.\n"
      "Changing --interval-ms or --points requires a new data directory. Other\n"
      "changes convert history and keep the old files under archive/.\n";
  write_all(1, s, sizeof(s) - 1);
}
