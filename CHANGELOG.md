# Changelog

## Unreleased

Works with 0.2.0 in either direction. Upgrade the hub and probes in any order. A hub returned to 0.2.0 lists offline devices again only when they reconnect. Their history stays.

1. fix(hub) Idle or unauthenticated connections no longer keep devices or browsers out. When every slot is taken, the oldest connection that has not identified itself gives way.
2. fix(hub) Wrong viewer passwords no longer delay admin sign-in.
3. fix(hub) Log at most 60 rejected devices a minute.
4. fix(cli) `add` and the dashboard print a command that passes the token through stdin, so it does not appear in the process list.
5. fix(probe) Skip FUSE mounts. A stalled one could stop sampling.
6. fix(probe) A CPU running above its advertised maximum leaves a gap in the frequency chart instead of stopping the probe.
7. fix(probe) Read the last line of `/etc/resolv.conf` and `/etc/hosts` correctly when it has no newline.
8. fix(history) Reject truncated v1 history before reading past its end.
9. feat(packaging) Restrict the system services further: fewer system calls, address families and devices. Disable core dumps and new privileges under OpenRC.
10. docs Add a [security policy](SECURITY.md).
11. feat(macos) Add experimental probe and hub builds for Apple Silicon and Intel, managed by launchd. See [Install on macOS](docs/how-to/install.md#macos).
12. feat(windows) Add an experimental probe and hub for x86-64, managed as Windows services. See [Install on Windows](docs/how-to/install.md#windows).
13. feat(dashboard) Hide metrics that a device does not report.

## 0.2.0

1. feat(cli) Manage the probe and hub with `up`, `down`, `status` and `set`. Bare commands show status.
2. feat(hub) Register and revoke devices from the CLI or dashboard. A single-use token expires after 10 minutes. Managed hubs require keys on every interface.
3. feat(packaging) Ship systemd system and user units, separate service accounts and OpenRC services. Publish signed Alpine packages for x86_64 and aarch64.
4. breaking(cli) Use `run` before foreground options and `--data-dir` for output. Follow the [migration guide](docs/how-to/upgrade.md) to reuse existing keys and history.
5. feat(probe) Record CPU steal, disk read and write rates, disk busy share, filesystem inodes and read-only state, and CPU use by service. Select a disk with `--drive`.
6. feat(history) Keep up to 365 days of history, with 180d and 365d ranges. 1h windows that hold one sample store only the mean.
7. feat(probe) Record disk latency, OOM kills and swap activity. Average CPU frequency over each interval from `time_in_state`.
8. fix(probe) Exclude steal from CPU busy. Default `--thermal` to a CPU sensor. Peaks are stored to the sample interval.
9. feat(history) Convert history when CPUs, interfaces or disks change, and keep the old files under `archive/`. Restart when a CPU comes online instead of stopping.
10. breaking(protocol) Protocol v4 and schema v2. Upgrade the hub and every probe together. Both convert v1 history at startup.
11. feat(hub) Share the dashboard with a viewer password or allow public read access.
12. feat(network) Support IPv6: bracketed addresses such as `[2001:db8::1]:7070`, AAAA lookups and IPv6 nameservers. Managed hubs listen on `[::]:7070` for both families.
13. feat(dashboard) Save boards, device layouts, names and order on the hub. Import boards saved in the browser.

## 0.1.0

1. feat(probe) Sample CPU, memory, temperatures, network traffic, and I/O pressure on Linux.
2. feat(services) Track memory usage by systemd service.
3. feat(history) Keep up to 90 days of history on each monitored machine.
4. feat(hub) Collect probe histories and serve a dashboard for multiple machines.
5. feat(security) Encrypt and authenticate probe connections with per-device keys.
6. feat(sync) Backfill missing history when a probe reconnects to the hub.
7. feat(dashboard) Browse live and historical charts by machine and time range.
8. feat(build) Run as static Linux binaries on x86-64, ARM64, and ARMv6 or later.
