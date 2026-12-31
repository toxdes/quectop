# Metrics on macOS and Windows

This page describes how the experimental macOS and Windows builds measure each value. Metrics mean the same as [on Linux](probe.md#metrics) unless this page says otherwise.

The dashboard hides the charts for metrics that a system does not report. To install quectop, see [macOS](../how-to/install.md#macos) and [Windows](../how-to/install.md#windows).

## macOS

| Metric | How it is measured |
| --- | --- |
| CPU busy, user, and system | From the tick counters of each logical CPU. User includes nice. |
| CPU temperature | The hottest CPU sensor that AppleSMC reports. Apple Silicon falls back to IOHID sensors. |
| CPU frequency | Apple Silicon only. The average speed of each core while it was active, from IOReport. A core that stayed idle leaves a gap. |
| Memory used | Internal, wired, and compressed pages, minus purgeable pages. This is an estimate. |
| Swap used | Share of the swap space that is currently allocated. macOS changes this size as needed. |
| Swap activity | Bytes moved to and from swap files. |
| Network | `en*` interfaces, starting with `en0`. Use `--interface` for another one, such as `lo0`. |
| Disk I/O and latency | Fixed physical disks, such as `disk0`, without disk images. Use `--drive` for another one. |
| Disk capacity | Local volumes that Finder shows. FUSE volumes are always skipped. Use `--disk PATH` for one volume. Volumes on the same APFS disk share their free space, so do not add them up. |

Not available: I/O wait, steal, pressure, OOM kills, and disk busy.

Temperature and frequency come from private macOS interfaces, so they depend on the model and the macOS version. If the frequency sources or network interfaces change, the probe [converts its history](data-formats.md#convert-to-new-devices) when it starts.

### launchd jobs

`--services` takes labels that start with `user/` or `system/`, such as `system/com.apple.logd`. A system service cannot see `user/` jobs.

- RSS and CPU cover the job's main process and its running descendants.
- Uptime is the age of the main process.
- Jobs of other accounts report only their state and uptime.
- PSS, private memory, and cgroup memory are not available.

### Device names

Without a key file, the Mac's hostname is the device ID. Most Mac volumes ignore case, so don't give two devices IDs that differ only in case.

## Windows

| Metric | How it is measured |
| --- | --- |
| CPU busy, user, and system | All CPUs, in every processor group. |
| CPU frequency | The nominal clock times **% Processor Performance**, averaged over the interval. It can exceed the nominal clock. A core that stayed idle leaves a gap. |
| Memory used | Physical memory minus available memory. |
| Swap used | Used share of all page files. |
| Network | Adapters with a physical connector. Use `--interface "Ethernet 2"` for one adapter. Names longer than 15 bytes are shortened. |
| Disk I/O, busy, and latency | Physical disks that are not removable, and mounted disk images. `disk0` is Disk 0 in Task Manager. Use `--drive` for another one. |
| Disk capacity | Fixed drives with a letter. Use `--disk E:\` for a removable drive, or for a volume mounted in a folder. |

Not available: temperature, pressure, I/O wait, steal, OOM kills, and swap activity. Windows gives core temperatures only to kernel drivers. It counts reads from the page file together with other file reads.

If the network adapters change, the probe [converts its history](data-formats.md#convert-to-new-devices) when it starts.

### Services

`--services` takes service names, not display names.

- RSS, private memory, and CPU cover the service's process and its running descendants.
- Services that share one `svchost.exe` each report the whole process.
- Uptime is the age of the service's process.

### Hub address

The probe looks up the hub's name in the hosts file and through IPv4 DNS servers. It does not support mDNS names such as `hub.local`, or names that only a VPN resolves.

### Files

`run` stores data in `%LOCALAPPDATA%\quectop\data` and `%LOCALAPPDATA%\quectop-hub\data`. The hub reads device keys from `%LOCALAPPDATA%\quectop-hub\keys`. Only the owner, SYSTEM, and Administrators may have access to a key file. The hub's data directory must be on an NTFS drive.

If another program keeps a snapshot file open, the probe replaces it at the next publication instead.
