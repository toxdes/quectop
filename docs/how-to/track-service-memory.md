# Track service memory

quectop can show the state, uptime, memory and CPU use of the services on a machine.

## Choose the services

On the machine, list the services you want to track:

```sh
sudo quectop set --services nginx,postgresql,my-app
```

Use the names that `systemctl` shows. On Alpine, use the names in `/etc/init.d`.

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

If every figure is missing, check the service name.

For exactly where each value comes from, see the [probe reference](../reference/probe.md#services).
