# quectop

<!-- impeccable:product-schema 1 -->

## Platform
web

## Stack
The probe (`quectop`) and hub (`quectop-hub`) are static, position-independent C executables for AMD64, ARM64 and ARMv6. They use Linux system calls directly, with RELRO and stack protection.

The probe keeps history locally. With `--hub HOST:PORT` it streams over TCP and backfills gaps after a disconnect. The address can be IPv4, bracketed IPv6 or a hostname. The probe checks `/etc/hosts` before DNS.

`quectop-hub add` issues a single-use token valid for 10 minutes. The probe generates the permanent device key during enrollment. Subsequent connections use that key with [Noise](docs/reference/protocol.md).

The hub keeps the dashboard, `hosts.txt` and one replica per device in its data directory. The dashboard uses HTML, CSS and browser JavaScript. Serving that directory with a separate web server bypasses the managed hub's access controls.

## Product Purpose
Monitor severely constrained Linux machines, such as ARM64 single-board computers, with minimal CPU and memory overhead. Also support AMD64 Linux and a separate ARMv6 little-endian EABI build for compatible 32-bit ARM Linux systems (kernel 5.1+). Architecture selection is compile-time only; ARM32 helpers are absent from the 64-bit executables. The desired collection run time is below 100 ms, subject to measurement on the device.

## Capabilities and Constraints
Detect CPUs, frequency policies, network interfaces and whole disks at startup. Record CPU use and steal, pressure, memory, swap, OOM kills, temperature, frequency, network rates and disk I/O. The [data formats reference](docs/reference/data-formats.md#metrics) lists the counters and their precision.

Keep seven fixed-size histories from 1h to 365d. Match CPUs by ID and devices by name when hardware changes. Archive the old layout. Restart the probe when a CPU comes online. A change to the sample interval or point count requires a new data directory.

Keep each [schema conversion](docs/reference/data-formats.md#schema-policy) so a machine can skip releases. The probe and hub convert older histories at startup and retain the originals. The dashboard reads the current schema only.

Refresh mount information on kernel change notifications and filesystem capacities every ten minutes by default. Deduplicate filesystems. Only the latest snapshot holds capacities, inode counts and read-only flags.

Reuse the startup arena and scratch buffer. Grow filesystem metadata storage only when the mount list requires it. Batch 1h writes in about 1 KiB for up to a minute. Pending records stay visible in the live snapshot. Live and capacity snapshots can go on RAM storage to reduce SD card writes. Power loss can discard recent samples. History writes have no checkpoints or `fsync`.

Neither program needs libc, SQLite or worker threads. The probe has no HTTP server. Use `up` and `set` for managed services and `run` for foreground use.

The [dashboard](docs/reference/dashboard.md) shows one device or a board of tiles from several devices. The managed hub saves layouts, names and order for all viewers. Static and foreground dashboards keep layouts in the browser.

Keep the summary controls keyboard accessible. Per-core bars reuse the latest readings without another request. The Download tile shows the upload rate below the download rate. Switching interfaces also updates the network chart. Capacities use binary units and rates use decimal units.

Fit each axis to the selected history. Keep percentage axes within 0 to 100%. Inspecting a chart moves the cursor across all visible charts.

With `--services`, detect systemd or OpenRC and remove duplicate names. Append `.service` only on systemd. Report missing figures as unavailable and continue sampling.

Read service figures at publication time. Rotate the first service on each pass. A single kernel PSS read can exceed the 100 ms budget. Use no helper processes, librc or libdbus. Leave service state and accounting settings alone.

Sum mapped memory across the service cgroup and its descendants. Read `smaps_rollup` with `status` as the RSS fallback. Keep cgroup memory separate. Skip full process scans and full `smaps` reads. Limit traversal to 256 groups, 16 levels and 256 distinct PIDs. Reuse scratch space and discard the PID list after each pass.

Use `ActiveEnterTimestampMonotonic` for systemd uptime. Label OpenRC main-process age separately. The [Services panel](docs/reference/dashboard.md#services-panel) shows CPU use since the previous publication and defaults to PSS.

Reserve 30 extra bytes per service in the live snapshot. Store RSS and PSS as exact KiB varints, memory components to four significant digits and CPU use in 0.1% steps. Keep service figures out of history.

## Brand Commitments

Use the project name quectop. Keep the summaries above the charts and the numbers aligned across screen sizes. Use teal and violet lines on near-white panels in the light theme. Keep dashboard text at least 14px, including axes, legends, controls and tooltips.

## Evidence on Hand
No on-device performance measurements yet.
