# Build and test on macOS

The experimental macOS probe and hub use the same version, protocol and history files as Linux. Either hub can serve both kinds of probe.

## Build

Use the Xcode Command Line Tools, Bun and Python 3. From the repository root, run

```sh
make -B
python3 test/startup.py --target darwin .
```

The startup test uses a temporary directory, a temporary device key and loopback networking. It checks CPU, RAM, interface counters, mounted filesystems and history replication. On Apple Silicon, add `--require-sensors` to require temperature and frequency readings. In a logged-in session with Finder running, add `--require-services` to check Finder, the system logger and a missing job. With uv installed, run the full hub integration suite with `uv run test/hub.py`.

To build just the probe, run `make -B quectop`. Only the hub build needs Bun and Python. The binaries use macOS system libraries. Each build targets one architecture. Use `make -B release TARGET=darwin-arm64` for Apple Silicon or `make -B release TARGET=darwin-amd64` for Intel.

## Run locally

In separate terminals, run

```sh
./quectop-hub --http 127.0.0.1:7080
./quectop --hub 127.0.0.1:7070
```

Open <http://127.0.0.1:7080/>. CPU and network rates need a second sample. The default publication period is 30 seconds.

For a remote hub use a [device key](monitor-another-machine.md). Without a key the Mac hostname serves as the loopback device ID. Use IDs that differ by more than case on case-insensitive volumes.

## Measurements

- CPU busy, user and system shares come from logical CPU tick deltas. User time includes nice time.
- Temperature averages valid CPU sensors from AppleSMC. Apple Silicon can also use IOHID when SMC keys are unavailable.
- On Apple Silicon, each frequency series shows the average MHz while that core was active. The probe weights each speed by time spent at that speed, using IOReport counters and IORegistry frequency tables. A fully idle interval leaves a gap. Intel builds omit frequency.
- Used RAM estimates internal, wired and compressed pages minus purgeable pages. Swap reflects the current allocation, which can change.
- Network rates use 64-bit byte counters on `en*` interfaces, starting with `en0` when present. Use `--interface lo0` for loopback. Changing the interface list requires a new data directory.
- Disk capacity covers visible local device mounts. The probe skips auxiliary system volumes by default. Use `--disk PATH` to select a mount explicitly. APFS volumes can share free space, so avoid adding their capacities together.

Temperature and clock readings depend on private macOS interfaces and vary by model and OS version. The probe runs without sudo. If frequency discovery changes the number of series or their bit width, select a new `--data-dir` to preserve the old history.

The macOS probe omits Linux iowait and PSI. A Mac hub can still show them for Linux probes.

## Monitor launchd jobs

Use `--services user/com.apple.Finder,system/com.apple.logd` to track Finder and the system logger. Prefix each label with `user/` or `system/`. The probe uses the deprecated `SMJobCopyDictionary` lookup. Missing jobs and unavailable lookups appear as unavailable.

**Main RSS** and **Process age** describe the main process only. macOS can expose a system job's age while denying access to its memory. The probe leaves that value blank. Linux cgroup and PSS totals are unavailable.

## Start at login

For the default local setup, see [Homebrew services](homebrew.md). To use custom arguments, stop any foreground processes or Homebrew services first. Save this user LaunchAgent as `~/Library/LaunchAgents/com.toxdes.quectop.plist`. Replace the executable path with its absolute path. Launchd does not expand `~` or shell variables in arguments.

```xml
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Label</key><string>com.toxdes.quectop</string>
  <key>ProgramArguments</key>
  <array>
    <string>/absolute/path/to/quectop</string>
    <string>--hub</string><string>127.0.0.1:7070</string>
  </array>
  <key>KeepAlive</key><true/>
</dict>
</plist>
```

For a local hub, save a second copy as `com.toxdes.quectop-hub.plist`. Change the label to `com.toxdes.quectop-hub`, the executable to the hub's absolute path and the arguments to `--http` and `127.0.0.1:7080`.

Load each agent once, using its label below. The probe retries until the hub is ready.

```sh
label=com.toxdes.quectop
launchctl bootstrap "gui/$(id -u)" "$HOME/Library/LaunchAgents/$label.plist"
launchctl print "gui/$(id -u)/$label"
```

To stop it, run `launchctl bootout "gui/$(id -u)/$label"`. Remove its plist to prevent startup at the next login.

For startup before login, use a system LaunchDaemon with an unprivileged account and absolute data and key paths. On macOS 15 and later, a LaunchAgent connecting to a hub on the LAN may need Local Network permission even when the same command works in Terminal. Incoming hub connections are subject to the macOS firewall.
