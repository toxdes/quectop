# quectop probe reference

`quectop` samples one host and keeps that host's history in a data directory. It has no HTTP server and no dashboard. To see the data, stream it to [`quectop-hub`](hub.md).

The commands work on every platform. Paths and metrics here describe Linux. See [macOS](../how-to/macos.md) and [Windows](../how-to/windows.md) for the experimental builds.

## Synopsis

```sh
quectop [status] [--user]
quectop up [--token TOKEN | --stdin | --hub HOST:PORT --key-file FILE] [options] [--user] [--quiet]
quectop set [options] [--user] [--quiet]
quectop down [--user] [--quiet]
quectop run [options]
```

Run `quectop up` with the single-use token from the hub. Other local users can read a `--token` argument in process listings. Plain `up` prompts without echo and also accepts legacy `qt1_` credentials. Use `--stdin` with a pipe or private file, or [import an existing key](../how-to/upgrade.md). Subsequent `up` commands reuse the saved device key. Use `set --hub HOST:PORT` to move the same identity to another address. `down` retains credentials and history. See [service management](../how-to/run-at-boot.md) for paths and privileges.

`run` stays in the foreground. It can record locally without a hub. The table lists foreground defaults. Managed services require absolute data and live paths, a hub and a key. Their default system data directory is `/var/lib/quectop-managed`.

## Options

| Option | Default | Range | Description |
| --- | --- | --- | --- |
| `--data-dir DIR` | `$HOME/.local/state/quectop` | | Data directory. Created with missing parents, mode `0755` before umask. |
| `--live-dir DIR` | the data directory | | Directory for `live.v2.bin` and `disks.v2.bin`. Must exist. Use a RAM-backed directory to save writes to flash storage. |
| `--interval-ms N` | `5000` | 100–3600000 | Sampling period. |
| `--publish-ms N` | `30000` | 100–3600000 | Live snapshot period. Service queries and mount checks also run at this period. |
| `--points N` | `1000` | 16–10000 | Windows per history range. |
| `--disk-refresh-ms N` | `600000` | 1000–3600000 | Filesystem capacity refresh period. |
| `--disk PATH` | all local filesystems | | Report capacity for this mount point only. FUSE mounts such as sshfs are skipped, except `fuseblk`. |
| `--thermal PATH` | a CPU sensor | | Temperature sensor file, in millidegrees Celsius. See [Temperature](#temperature). |
| `--interface IF` | device-backed interfaces | | Track only interface `IF`. |
| `--drive NAME` | internal whole disks | | Track I/O for block device `NAME` only, such as `sda` or `nvme0n1`. |
| `--services LIST` | none | | Comma-separated system services to report. See [Services](#services). |
| `--hub HOST:PORT` | off | | Stream to `quectop-hub`. `HOST` is a name, an IPv4 address, or an IPv6 address in brackets, such as `[2001:db8::1]:7070`. |
| `--key-file FILE` | none | | Private `NAME HEX` file for `run` or initial import with `up`. Requires `--hub`. |
| `--version`, `-v` | | | Print `quectop 0.2.0` and exit. |
| `--help` | | | Print usage and exit. |

## Startup

At startup, the probe does the following steps in order:

1. Parses options. An unknown option or a bad value exits with status 1 and a message on stderr.
2. Creates the data directory, then prints its path to stdout.
3. Takes an exclusive lock on the data directory, and on `--live-dir` when that is a different directory. A second probe on the same directory exits with `another quectop owns this data directory`.
4. Reads the host name from `uname`.
5. Detects online CPUs, CPU frequency policies, network interfaces, and disks.
6. Converts version 1 history in the data directory, then history written for other devices. See [Convert version 1 history](data-formats.md#convert-version-1-history) and [Convert to new devices](data-formats.md#convert-to-new-devices).
7. Opens the seven history files, or creates them when they are missing.

The default data directory requires an absolute `$HOME`. The probe does not read `XDG_STATE_HOME`.

## Files

The probe writes these files.

| File | Directory | Written |
| --- | --- | --- |
| `1h.v2.bin` | data | Every completed 1h window, batched in about 1 KiB writes, at most 60 s apart. |
| `1d.v2.bin`, `7d.v2.bin`, `30d.v2.bin`, `90d.v2.bin`, `180d.v2.bin`, `365d.v2.bin` | data | When each window closes. |
| `live.v2.bin` | live | Every `--publish-ms`. Replaced atomically. |
| `disks.v2.bin` | live | After each capacity refresh or mount change. Replaced atomically. |

The [data formats reference](data-formats.md) describes their layout.

The device layout covers the CPU IDs, the frequency policies, the frequency source, the frequency bit width, the interfaces, and the disks. When it changes, the probe converts history at startup and keeps the old files under `archive/`. `--interval-ms` and `--points` are fixed for a set of history files. A change to either makes startup fail with a configuration mismatch. To change them, use a new data directory.

On SIGTERM, the probe writes buffered completed 1h records before exiting. The current window remains incomplete. History writes skip `fsync`. On power loss, it can lose the summaries in memory, the 1h records that are not yet flushed, and recent writes.

### Clock changes

History records are stored by wall-clock time. At startup, the probe reads the start time of the newest valid record in each history file. A window that is not newer than that record means that the wall clock has gone back, for example after a boot without a battery-backed clock. The probe does not store such a window while the kernel reports the clock as unsynchronized, so stored history is never overwritten. Live values are still published. When NTP has synchronized the clock, the probe stores every window, even when a stored record is dated later.

## Hub connection

With `--hub`, the probe also streams its files to the hub. The probe's own files stay the source of truth, and the hub keeps a replica.

- The probe resolves `HOST` again before every connection. It reads `/etc/hosts` first. It then sends an A or AAAA query over UDP to a `nameserver` from `/etc/resolv.conf`, IPv4 or IPv6, with a 3 s timeout for each one. With no nameserver listed, it uses `127.0.0.1`. The probe does not support search domains or mDNS.
- A name starts with IPv4. The probe switches to the other family when a lookup finds no address of the current family, or when a connection fails before streaming. It keeps a family that works.
- `--hub` rejects a URL. Write `hub.example.com:7070`, not `http://hub.example.com:7070`.
- After a failed or lost connection, the probe retries after 1 s. Each failure doubles the delay, up to 60 s.
- The connection and handshake each have a 10 s deadline. The probe waits up to 60 s for RESUME.
- The probe sets `TCP_USER_TIMEOUT` to 3 × the effective publication period + 60 s. The hub uses the same idle limit. The effective period is `--publish-ms` rounded up to a multiple of `--interval-ms`.
- After each connection, the probe sends missing history buckets oldest first. If the hub reports a bucket from the future after a clock correction, the probe resends its retained window.
- Data waits in a 32 KiB outbox. When the outbox is full, the probe drops the connection, and the next connection resumes the stream. A snapshot that does not fit in the outbox is skipped until the next one.
- The [hub protocol reference](protocol.md) describes the wire format.

### Host ID

The hub files each host under an ID:

- With `--key-file`, the ID is the name on the key line.
- Without `--key-file`, the ID is the contents of `/etc/machine-id`.
- When `/etc/machine-id` is missing, the ID is the host name.

### Key file

The key file holds one line, `NAME HEX`, where `HEX` is 64 hex digits (32 bytes).

- The probe requires a private regular file. Use `chmod 600 FILE` to restrict its permissions.
- A foreground probe permits a zero key only on loopback (`127.0.0.0/8` or `::1`). All other destinations require a nonzero key from `--key-file`.

## Services

`--services` takes one name or a comma-separated list, such as `nginx,postgresql.service,my-app`. Use one `--services` option only.

### Service manager

The probe picks the manager once, at startup:

- It uses systemd when `/run/systemd/system` exists.
- Otherwise, it uses OpenRC when `/run/openrc` exists.

### Names

The probe cleans up the list before it uses it:

- With systemd, a name without `.service` gets the suffix.
- With OpenRC, names are used as written.
- Duplicate names are removed.
- An empty or invalid name stops startup.

### Missing data

A missing manager, service, or permission makes that value unavailable. It never stops sampling.

The probe reports these values for each service:

| Value | Source |
| --- | --- |
| State | systemd `ActiveState`, or the OpenRC state directory. |
| Uptime | systemd `ActiveEnterTimestampMonotonic`, or the age of the OpenRC main process. |
| Cgroup memory | systemd `MemoryCurrent`, or the cgroup's `memory.current` (v2) or memory usage (v1). |
| CPU | `usage_usec` in the cgroup v2 `cpu.stat`, averaged since the previous publication. 100% is one CPU. The first publication has none. |
| RSS, PSS, USS, and PSS by anonymous, file, and shared memory | Sum of `/proc/PID/smaps_rollup` over every process in the service cgroup and its descendants. |

### Limits

- The probe counts at most 256 processes and walks at most 16 cgroup levels for each service.
- All service queries in one publication share a 100 ms budget, and the first service rotates between publications.
- One `smaps_rollup` read in the kernel can exceed the budget.

The probe checks each process's cgroup before and after reading its memory. A mismatch makes the mapped totals unavailable. Processes can still move between checks, so totals are best-effort snapshots.

The probe starts no helper processes and changes no accounting settings. It never controls services.

## Metrics

| Metric | Source | Precision |
| --- | --- | --- |
| Per-core CPU busy | `/proc/stat` | 0.1% |
| CPU overall, user, system, iowait, and steal | `/proc/stat` | 0.1% |
| CPU, memory, and I/O pressure | `/proc/pressure/{cpu,memory,io}`, the `some` line | 0.1% |
| Memory used | `MemTotal` and `MemAvailable` in `/proc/meminfo` | 0.1% |
| Swap used | `SwapTotal` and `SwapFree` in `/proc/meminfo` | 0.1% |
| Temperature | `--thermal` file | 0.1 °C, from −204.8 to 204.7 |
| CPU frequency, for each policy | Average from `stats/time_in_state`, else `cpuinfo_cur_freq`, else `scaling_cur_freq` | 1 MHz |
| OOM kills | `oom_kill` in `/proc/vmstat` | 1 kill, up to 15 per window |
| Swap activity | `pswpin` plus `pswpout` in `/proc/vmstat`, times the page size | 3 significant digits |
| Receive and transmit rate, for each interface | `/proc/net/dev` | 3 significant digits |
| Disk busy, for each disk | Field 10 of `/proc/diskstats` | 0.1% |
| Disk read and write rate, for each disk | Fields 3 and 7 of `/proc/diskstats`, 512-byte sectors | 3 significant digits |
| Disk latency, for each disk | Fields 4 and 8 over fields 1 and 5 of `/proc/diskstats` | About 3.5% |
| Filesystem capacity, inodes, and read-only flag | `statfs` on each local mount | 1 KiB, 1 inode |

The CPU definitions follow `/proc/stat`:

- Busy excludes idle, iowait, and steal.
- User includes nice.
- System includes IRQ and softIRQ.
- Steal is reported on its own: the time a hypervisor ran other guests on this machine's CPUs.

### Temperature

Without `--thermal`, the probe reads the first match:

1. A `thermal_zone` (0–31) whose `type` contains `cpu` or is `x86_pkg_temp`.
2. A `hwmon` (0–31) named `coretemp`, `k10temp`, `zenpower`, or `cpu_thermal`. It reads `temp2_input` when `temp2_label` is `Tdie`, else `temp1_input`.
3. `/sys/class/thermal/thermal_zone0/temp`.

### Frequency

With `stats/time_in_state`, each value is the policy's average over the interval, so short boosts count. Without it, the value is a reading at sample time.

### Pressure

Each pressure value is the share of the interval in which at least one task stalled. The probe computes it from the cumulative microsecond counter, not from the kernel's averages. A kernel without PSI leaves gaps in the history.

### Interfaces

By default, the probe tracks interfaces where `/sys/class/net/IF/device` exists. Bridges, `veth` devices, VPN tunnels, and loopback have no such entry, so the probe skips them.

### Disks

By default, the probe tracks whole disks where `/sys/block/NAME/device` exists, and `removable` and `ro` are `0`. Partitions, loop, RAM, zram, and device-mapper devices have no such entry, so the probe skips them. A disk attached after startup is ignored until the probe restarts.

Busy is the share of the interval with at least one request in flight. A disk that serves requests in parallel, such as an NVMe drive, can be at 100% busy with capacity to spare. Latency shows whether that disk is slow: it is the mean time of the requests completed in the interval, queueing included. An interval without completed requests has no latency.

### Filesystems

The probe reports block-device filesystems (sources under `/dev/`) and ZFS pools. It removes duplicate filesystems. Filesystems without inode counts, such as Btrfs, report none. "Available" is the space that a user without root privileges can use.

### Missing readings

A missing reading is stored as a gap, not as zero. The probe ignores a new interface or disk until it restarts. When a new CPU ID appears, the probe writes its pending 1h records, prints `quectop: CPU added; restarting`, and starts itself again, which converts its history.

