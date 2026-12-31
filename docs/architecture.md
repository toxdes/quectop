# Architecture

This page explains how quectop works inside, and why. It is for people who want to change quectop or are curious about it. You don't need it to use quectop.

quectop is made for machines with little memory, CPU, and flash storage, so the monitor itself must use as little as possible. Most decisions below follow from that.

## Components

```text
 device                          hub machine                     browser
┌──────────────────┐   TCP     ┌──────────────────┐   HTTP     ┌───────────┐
│ quectop (probe)  │ ────────▶ │ quectop-hub      │ ─────────▶ │ dashboard │
│ samples, keeps   │ encrypted │ keeps a replica  │  static    │ decodes   │
│ its own history  │           │ as a static site │  files     │ the files │
└──────────────────┘           └──────────────────┘            └───────────┘
```

| Component | Role |
| --- | --- |
| `quectop` (the probe) | Runs on each monitored device. It samples the device and writes its own history files. It does not listen on any port. |
| `quectop-hub` (the hub) | Accepts connections from probes. It keeps an exact copy of each device's files in a directory that is also a website. |
| Dashboard | HTML, CSS, and JavaScript. The browser downloads the binary data files and decodes them. |

The probe always opens the connection to the hub. The hub never connects to a device. A device therefore needs no open port, and works behind NAT without extra setup.

## Data ownership

The probe writes its history to local storage first, whether or not a hub is configured. The hub holds a replica of those files.

This design limits the effect of outages. While the network or the hub is unavailable, the probe continues to write locally. When the connection returns, the hub reports the newest bucket that it holds for each range. The probe then sends the missing buckets from its files, oldest first. The hub needs no database and no merge logic, because each bucket is written to the same offset in the replica as in the original.

## Runtime environment

The compiler selects the platform in `platform.h`. On Linux both binaries call the kernel directly through `linux/runtime.h`. `linux/start.S` and `linux/boot.c` replace the C runtime startup code. `runtime.h` supplies the few helpers that libc would otherwise provide. Linux-only source files live under `linux/`.

The experimental [macOS build](how-to/install.md#macos) uses libSystem, Mach, BSD sockets and `poll`. Only the probe links IOKit and CoreFoundation. On Apple Silicon it resolves IOReport at runtime for CPU clocks. macOS source files live under `darwin/`. The platform-specific samplers feed the same encoders, and the hub infers available metrics from the snapshots it receives.

The experimental [Windows build](how-to/install.md#windows) has no C runtime either. Files and sampling mostly use `ntdll`, clocks read the page the kernel shares with every process, and sockets use Winsock. Its source files live under `windows/`.

### Reasons for avoiding libc

Without libc, the Linux binaries are fully static. They run on any system with Linux 5.1 or later and do not depend on installed library versions. To measure the sizes, run `make && ls -l quectop quectop-hub`.

The disadvantage is that each system call needs a number for each architecture, and the numbers differ between AMD64, ARM64, and ARMv6. `test/abi.py` checks core runtime calls on all three architectures. The architecture is selected at compile time, so the 64-bit binaries contain no ARM32 code.

### Managed services

`cli.h` separates short administration commands from foreground monitoring. `manager.h` runs the installed service manager with fixed paths and arguments: systemd or OpenRC on Linux (`linux/manager.h`), launchd on macOS (`darwin/launchd.h`) and the service control manager on Windows (`windows/service.h`). System commands use a fixed environment. The service runs as a separate unprivileged account. There is no management socket.

`admin_io.h` serializes changes with a private lock. Individual settings and registry updates use a temporary file, `fsync`, rename and directory sync. `enroll.h` handles the bounded device registry. A managed process holds a read lock on byte 1 of its settings file. It locks byte 0 when the hub is listening or the probe has received RESUME. The CLI checks these locks without polling inside the monitor or writing heartbeat files. `linux/admin.h`, `darwin/admin.h` and `windows/admin.h` supply accounts, permissions and prompts. On Windows, access lists stand in for owners and modes (`windows/auth.h`), so the same checks apply.

### Memory

The probe determines the device layout once at startup in `topology.h` and allocates one arena of the required size. Normal Linux sampling performs no allocations. Reads from `/proc` and `/sys` share one scratch buffer, and file descriptors stay open between samples. On Darwin, Mach supplies a CPU buffer to release after each sample. The probe reuses its interface buffer until it needs more space.

### Concurrency

Each program runs one event loop using `ppoll` on Linux, `poll` on macOS and `WSAPoll` on Windows.

- The probe sleeps until its next sample. With `--hub`, it polls one nonblocking socket until the same deadline.
- The hub polls all probe and HTTP connections together.

## Sampling

At every `--interval-ms`, `main.c` runs these steps:

1. `collect` (`sampling.h`) reads the counters from `/proc` and `/sys` on Linux (`linux/sampling.h`), or from Mach and `sysctl` on macOS (`darwin/sampling.h`), or from `ntdll` queries and performance counters on Windows (`windows/sampling.h`), and converts them to fixed-precision values.
2. `update_tiers` (`history.h`) adds the sample to the open window of each of the seven ranges: 1 hour, 1 day, 7, 30, 90, 180, and 365 days. Each window keeps the mean, the maximum, and the time of the maximum. Memory, swap, temperature, and frequency also keep the minimum. A 1h window that holds one sample keeps only the mean. The raw sample is then discarded.
3. A window that closes becomes one fixed-size record. The record is written to the slot that its start time selects, so the file needs no write cursor. The 1h range batches its records into writes of about 1 KiB.
4. At every `--publish-ms`, the probe writes `live.v2.bin` atomically. The snapshot holds the latest sample, the open windows, the 1h records not yet written, and the service figures. In the same step, the probe checks for mount changes (`disks.h`) and queries services (`services.h`).

History files have a fixed size. The [four-core example](reference/data-formats.md#example-size) uses 676 KiB across seven files.

### Record encoding

A record stores each metric at the precision that it needs, such as 10 bits for a percentage in 0.1% steps. Small records reduce writes to flash storage. The [data formats reference](reference/data-formats.md) describes the layout.

### Durability

History writes skip `fsync`. On power loss, it loses at most the open windows and the most recent writes. Each record has a checksum, so a reader skips a partially written record. Calling `fsync` on every write would increase flash wear for data that the next sample replaces.

### Clock changes

Each device uses its own wall clock, and no clock is shared between devices. A device without a battery-backed clock can boot with a time in the past and step forward when NTP synchronizes. Records are placed by their start time, so a record with a past time would overwrite real history. While the kernel reports the clock as unsynchronized, the probe therefore does not store a window that is not newer than the newest stored record. The [probe reference](reference/probe.md#clock-changes) describes the rule.

The dashboard decides whether a device is offline from the hub's connection state in `hosts.txt`, and measures freshness with the browser clock only. A wrong device clock therefore does not make a device appear offline.

## Hub

The hub (`hub/main.c`) runs these modules in one loop:

| Module | Function |
| --- | --- |
| `hub/intake.h` | Performs the handshake for each probe connection and validates every frame before it is written to a replica file. An invalid frame closes the connection. |
| `hub/hosts.h` | Maintains the host table and writes `hosts.txt`, which lists each host and its connection state. |
| `hub/keys.h` | Looks up each device's key in the keys file. The file is read on every new connection, so key changes apply without a restart. |
| `hub/http.h` | Optional static file server for `--http`. |

### Static site

The managed server checks sessions before serving private data. The CLI and browser share a device registry. The hub saves board and device page layouts and device labels in `.devices/boards.v1.bin` outside the site directory. A four-byte revision precedes the UTF-8 JSON payload. The hub rejects stale writes.

### Dashboard assets

At build time, `scripts/assets.py` and `hub/assets.S` embed the bundled dashboard into `quectop-hub`. At startup, the hub writes these files to its data directory when their revision has changed. The installed dashboard therefore always matches the hub version.

## Security

### Authentication and encryption

Every connection uses the [Noise](https://noiseprotocol.org/) handshake `Noise_NNpsk0_25519_ChaChaPoly_SHA512`, with the device's 256-bit key as the pre-shared key. The probe sends no data until the hub has proven that it holds the same key, so an impostor hub learns only the device ID. Each connection uses new X25519 ephemeral keys, so a key that is compromised later cannot decrypt recorded traffic. The [protocol reference](reference/protocol.md) describes the details.

### Cryptographic implementation

`noise.h` contains about 150 lines that combine primitives from [Monocypher](https://monocypher.org/) 4.0.3. Monocypher is included unmodified in `vendor/monocypher/`. `test/crypto.py` checks the implementation against external test suites: Wycheproof, the cacophony Noise vector, and the `noiseprotocol` Python package.

### Hub protections

- Managed hubs require a device key on every interface. A foreground hub accepts unkeyed probes only on loopback and only when the keys file is absent.
- Both programs refuse key files that other users can read.
- The hub has fixed limits: 64 probes, 32 HTTP clients, and 10 s to complete a handshake.
- The Linux binaries are static position-independent executables, with address space layout randomization, read-only relocations, and stack protection.

### Known limitations

- The device ID is sent unencrypted, because the hub needs it to select the key.
- A hub started with `run`, or another web server that serves the data directory, has no sign-in.
- A client without a key can still open connections. When all 64 slots are taken, the oldest connection that has not proven its key gives way.

## Design constraints

| Constraint | Effect |
| --- | --- |
| Fixed layouts | CPU IDs, interfaces, disks, the sample interval, and the point count determine the record size. A device change converts history at startup and archives the old files (`convert.h`). An interval or point count change requires a new data directory. |
| Versioned file names | Each file name includes its schema version, such as `live.v2.bin`. A format change creates new files and leaves old ones in place. Readers support only the current version. Each schema change adds one `v(n-1)` to `v(n)` conversion to `convert.h`, and startup runs them in order. See [Schema policy](reference/data-formats.md#schema-policy). |
| Bounded work | Text lines are limited to 4095 bytes. Service queries share a 100 ms budget for each publication. Network operations never block the sample loop. When the probe reaches a limit, the affected value becomes unavailable, and sampling continues. |
| No runtime cost from refactoring | `AGENTS.md` requires that refactoring adds no CPU work, memory, or I/O. `test/overhead.py` compares the generated assembly. |

## Source files

| File | Content |
| --- | --- |
| `main.c` | Probe options and the sample loop |
| `topology.h` | Device discovery and the startup arena |
| `sampling.h`, `metrics.h` | Reading and packing measurements |
| `history.h` | Ranges, history files, and the live snapshot |
| `disks.h` | Filesystem discovery and capacity snapshots |
| `services.h` | Service state and memory |
| `uplink.h`, `resolve.h` | Hub connection and name lookup |
| `protocol.h`, `noise.h`, `auth.h` | Wire format, handshake, and key lines |
| `hub/` | The hub |
| `web/` | The dashboard. `codec.js` decodes the data files, `tiles.js` renders one metric of one device, and `app.js` loads devices and manages views and boards. |
| `platform.h`, `runtime.h`, `net.h`, `lines.h`, `datadir.h` | System calls and shared helpers |
| `linux/` | System calls, process startup, ARMv6 integer helpers and the Linux side of the files above |
| `darwin/`, `windows/` | The same for macOS and Windows |
| `web/icons/` | [Tabler Icons](https://tabler.io/icons) 3.53.0, MIT license. Reduced to their drawing paths and inlined at build time. |
| `vendor/monocypher/` | Cryptographic library, unmodified |
| `test/` | Tests. See [Run the tests](how-to/run-the-tests.md). |
