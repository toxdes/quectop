# Build and test on macOS

The experimental macOS probe and hub use the same version, protocol and history files as Linux. Either hub can serve both kinds of probe.

## Build

Use the Xcode Command Line Tools, Bun and Python 3. From the repository root, run

```sh
make -B
python3 test/startup.py --target darwin .
```

The startup test uses a temporary directory, a temporary device key and loopback networking. It checks CPU, RAM, swap activity, disk and interface counters, mounted filesystems and history replication. On Apple Silicon, add `--require-sensors` to require temperature and frequency readings. In a logged-in session with Finder running, add `--require-services` to check Finder, the system logger and a missing job. `python3 test/cli.py` checks the service commands in a temporary home with a stand-in for `launchctl`. With uv installed, run the full hub integration suite with `uv run test/hub.py`.

To build just the probe, run `make -B quectop`. Only the hub build needs Bun and Python. The binaries use macOS system libraries. Each build targets one architecture. Use `make -B release TARGET=darwin-arm64` for Apple Silicon or `make -B release TARGET=darwin-amd64` for Intel.

## Start the services

Choose by how the Mac is used.

| | [MacBook or desktop](#as-yourself) | [Always-on Mac or hub](#as-a-system-service) |
| --- | --- | --- |
| Option | `--user` | none |
| Needs `sudo` | No | Yes |
| Runs | While you are signed in | From boot |
| Account | Yours | A hidden, unprivileged account |
| Can track your own launchd jobs | Yes | No |

[Monitor another machine](monitor-another-machine.md) covers tokens, the dashboard and revocation. [Run at boot](run-at-boot.md#lifecycle) covers `status`, `set` and `down`. Add `--user` to each command if you started the service with it. The hub accepts `--user` too.

### As yourself

1. On the hub, run `sudo quectop-hub add macbook`.
2. On the Mac, copy the probe to a folder where it can stay. launchd starts it from there.

	```sh
	mkdir -p ~/bin
	install -m 0755 quectop ~/bin/
	```

3. Run the printed command without `sudo`, with the path to the probe and `--user`:

	```sh
	echo qt2_… | ~/bin/quectop up --stdin --user
	```

A LaunchAgent starts the probe when you sign in. It needs a desktop session. macOS 15 and later may ask for Local Network permission to reach a hub on the LAN.

Settings live in `~/.config/quectop-managed`, data in `~/.local/state/quectop-managed` and the log in `~/Library/Logs/quectop.log`. To remove everything, including the history, run `~/bin/quectop down --user`, then delete these and the program.

### As a system service

Copy the programs to a system directory first, because the service accounts cannot read your home directory.

```sh
sudo mkdir -p /usr/local/bin
sudo install -m 0755 quectop quectop-hub /usr/local/bin/
sudo quectop-hub up
sudo quectop-hub add macmini
```

Run the printed command on the probe. Incoming hub connections are subject to the macOS firewall.

The first `up` creates a hidden, unprivileged account and a launchd job that starts at boot.

| Program | Account | Settings, credentials and data | Log |
| --- | --- | --- | --- |
| Probe | `_quectop` | `/Library/Application Support/quectop-managed` | `/Library/Logs/quectop.log` |
| Hub | `_quectophub` | `/Library/Application Support/quectop-hub-managed` | `/Library/Logs/quectop-hub.log` |

To remove everything, run `sudo quectop down`, then delete the directory, the log and the account with `sudo dscl . -delete /Users/_quectop` and `sudo dscl . -delete /Groups/_quectop`. This also deletes the history.

## Run in the foreground

In separate terminals, run

```sh
./quectop-hub run --http 127.0.0.1:7080
./quectop run --hub 127.0.0.1:7070
```

Open <http://127.0.0.1:7080/>. CPU and network rates need a second sample. The default publication period is 30 seconds.

Without a key the Mac hostname serves as the loopback device ID. Use IDs that differ by more than case on case-insensitive volumes.

## Measurements

- CPU busy, user and system shares come from logical CPU tick deltas. User time includes nice time.
- Temperature is the hottest valid CPU sensor from AppleSMC, like a CPU package sensor on Linux. Apple Silicon can also use IOHID when SMC keys are unavailable.
- On Apple Silicon, each frequency series shows the average MHz while that core was active. The probe weights each speed by time spent at that speed, using IOReport counters and IORegistry frequency tables. A fully idle interval leaves a gap. Intel builds omit frequency.
- Used RAM estimates internal, wired and compressed pages minus purgeable pages. Swap reflects the current allocation, which can change. Swap activity counts bytes moved to and from swap files.
- Disk I/O and latency cover fixed physical disks, such as `disk0`, without disk images. Use `--drive disk4` to select another disk.
- Network rates use 64-bit byte counters on `en*` interfaces, starting with `en0` when present. Use `--interface lo0` for loopback.
- Disk capacity covers visible local device mounts. The probe skips auxiliary system volumes by default and FUSE volumes always. Use `--disk PATH` to select a mount explicitly. APFS volumes can share free space, so avoid adding their capacities together.

Temperature and clock readings depend on private macOS interfaces and vary by model and OS version. The probe runs without sudo. If the interfaces or frequency series change, the probe [converts its history](../reference/data-formats.md#convert-to-new-devices) at startup and keeps the old files under `archive/`.

Not available: iowait, steal, pressure stalls, OOM kills and disk busy time, because macOS does not count them. A Mac hub still shows them for other probes.

## Monitor launchd jobs

Use `--services user/com.apple.Finder,system/com.apple.logd` to track Finder and the system logger. Prefix each label with `user/` or `system/`. The system service cannot see `user/` jobs. The probe uses the deprecated `SMJobCopyDictionary` lookup. Missing jobs and unavailable lookups appear as unavailable.

RSS and CPU use add up the job's main process and its descendants. A child process that has exited no longer counts. Uptime is the age of the main process. macOS shows memory and CPU use only to a process's owner, so the system service reports only the state and age of other accounts' jobs. Install the probe with `--user` to measure your own jobs. PSS, private and cgroup memory are unavailable.
