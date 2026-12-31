# Track service memory

quectop can show the state, uptime, memory and CPU use of the services on a machine.

## Choose the services

On the machine, list the services you want to track:

```sh
sudo quectop set --services nginx,postgresql,my-app
```

Which names to use depends on the system:

| System | Names | Example |
| --- | --- | --- |
| Linux with systemd | As `systemctl` shows them | `nginx,postgresql` |
| Alpine Linux | As in `/etc/init.d` | `nginx,postgresql` |
| macOS | The launchd label, with `user/` or `system/` before it | `user/com.apple.Finder,system/com.apple.logd` |
| Windows | The service name, not the display name | `"EventLog,Spooler"` |

The dashboard now has a **Services** panel for that machine. To change the list, run the command again with all the services you want.

## Read the figures

There are several ways to count the memory of a service, because processes share some of it. The panel shows **PSS** by default. Use the selector to change it, or open **Breakdown** to see everything.

| Figure | What it counts |
| --- | --- |
| **PSS** | The service's memory, with shared memory divided among the processes that use it. The best figure for comparing services. |
| **RSS** | The service's memory, with shared memory counted in full for every process. It is often too high. |
| **Private** | Only memory that no other process uses. |
| **Cgroup** | Everything the kernel charges to the service, including cached files. |

None of them tells you exactly how much memory you would get back by stopping the service.

CPU use is measured since the last update. 100% is one CPU core.

## If a figure is missing

A figure that quectop cannot read shows as `-`. Some kernels don't let quectop read the memory details of other users' processes. PSS and Private are then missing, and RSS still works.

On macOS, quectop can measure only the processes of the account it runs as. To measure your own jobs, [run it with `--user`](run-at-boot.md#run-without-root).

If every figure is missing, check the service name.

For exactly where each value comes from, see the reference for [Linux](../reference/probe.md#services), [macOS](../reference/macos-windows.md#launchd-jobs) or [Windows](../reference/macos-windows.md#services).
