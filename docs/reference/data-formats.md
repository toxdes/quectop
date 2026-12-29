# Data formats reference

The probe writes these files, and the hub keeps byte-identical copies. The dashboard decodes them in `web/codec.js`. The C writers are in `history.h`, `metrics.h`, and `disks.h`. `convert.h` converts version 1 history and history written for other devices.

## Conventions

- All integers are little-endian.
- Bit fields pack starting at the least significant bit.
- Every field is encoded byte by byte at a fixed offset. No C structure is written to a file directly.
- Checksums are FNV-1a 32-bit.

Each file name carries its schema version:

| File | Schema constant |
| --- | --- |
| `1h.v2.bin`, `1d.v2.bin`, `7d.v2.bin`, `30d.v2.bin`, `90d.v2.bin`, `180d.v2.bin`, `365d.v2.bin`, `live.v2.bin` | `QUECTOP_SCHEMA_VERSION` in `protocol.h`, `schemaVersion` in `web/codec.js` |
| `disks.v2.bin` | `QUECTOP_DISK_SCHEMA_VERSION` in `protocol.h`, `diskSchemaVersion` in `web/codec.js` |

After a schema change, the probe writes new file names in the same directory. Files with other versions are left in place.

### Schema policy

Every layout change bumps the schema version. Readers decode only the current version. Each schema change ships a conversion from the previous version only, `v(n-1)` to `v(n)`, and later releases keep it. At startup, the probe and hub run the conversions in order, each one when its source files exist and its target files do not. A direct conversion across several versions is added only when a stepwise one cannot keep the data. The application version, 0.2.0, is separate from the schema version.

## Metrics

Here, `N` is the CPU count, `F` the number of frequency policies, `I` the interface count, `D` the disk count, and `W` the frequency width in bits. There are `M = N + 13 + 2D + F + 2I + 2D` metrics, in this order:

| Order | Metrics | Bits each | Encoding |
| --- | --- | ---: | --- |
| 1 | `N` per-core CPU busy | 10 | 0.1% steps |
| 2 | Eight values: CPU overall, user, system, iowait, steal, CPU pressure, memory pressure, and I/O pressure | 10 | 0.1% steps |
| 3 | `D` disk busy shares | 10 | 0.1% steps |
| 4 | OOM kills | 4 | Count, saturating at 15. A record stores the window total. |
| 5 | Memory used, then swap used | 10 | 0.1% steps |
| 6 | Temperature | 12 | 0.1 °C steps, biased by 2048 |
| 7 | `F` frequencies | `W` | MHz. `W` is 1–16, from the highest `cpuinfo_max_freq` or Apple Silicon frequency table entry. |
| 8 | Receive, then transmit, for each interface | 14 | 10-bit mantissa (0–999), 2-bit decimal count (0–2), and 2-bit unit (B, KB, MB, or GB) |
| 9 | Read, then write, for each disk | 14 | As order 8 |
| 10 | Swap activity, in and out together | 14 | As order 8 |
| 11 | `D` disk latencies | 9 | 0 is none. Code `c` is `500 ns × 2^((c − 1) / 20)`, up to about 24 s. |

A full value set takes `V = 10(N+10+D) + 16 + FW + 14(2I+2D+1) + 9D` bits. A rate above 999 GB/s stops the probe with an error.

Latency examples: 1 µs is code 21, 5 ms is code 267. Each step is about 3.5%.

The minimum set covers only memory, swap, temperature, and frequencies. It takes `L = 32 + FW` bits.

## Device metadata

Device metadata follows each file header. The probe compares it byte for byte on restart.

1. CPU IDs, each `id_bits` wide. `id_bits` is the smallest width that holds the highest ID.
2. `F` pairs of the policy's first CPU ID (`id_bits`) and a 1-bit source flag. The flag is `1` for `cpuinfo_cur_freq` and `0` for `stats/time_in_state` or `scaling_cur_freq`. Apple Silicon has one pair per core and sets the flag to `1`.
3. Padding to a byte.
4. `I` interface names, each a `u8` length (1–15) and the name bytes.
5. `D` disk names, each a `u8` length (1–31) and the name bytes.

## History files

Each history file has a 64-byte header, the device metadata, then `points − 1` fixed-size record slots.

| Offset | Field |
| ---: | --- |
| 0 | `QUECTOPH` |
| 8 | `u32` version, points, span, width, interval_ms, record_bytes, tier |
| 36 | `u32` CPU count, metric count, complete header bytes, CPU ID bits |
| 52 | `u16` interface count, `u16` disk count |
| 56 | `u16` frequency count, `u8` frequency bits, `u8` reserved (0) |
| 60 | FNV-1a over bytes 0–59 and the device metadata |
| 64 | Device metadata |

### Ranges

The seven tiers cover 1 hour, 1 day, and 7, 30, 90, 180, and 365 days.

- A window is `ceil(span / (points − 1))` seconds wide.
- A 1h window is at least `ceil(interval_ms / 1000)` seconds.
- The start time of a record selects its slot, so the file has no write cursor.

A record holds these fields, in order:

1. Window index, `bits_needed(0xffffffff / width)` bits. The window start is `index × width` Unix seconds.
2. `M` validity bits.
3. Mean set, `V` bits.
4. Minimum set, `L` bits.
5. Maximum set, `V` bits.
6. `M` peak offsets, each `bits_needed((width − 1) / step)` bits: the time from the window start to each maximum, in steps. `step` is 1 s below a 2 s interval, else `interval_ms / 1000` s, rounded down.
7. Padding to a byte.
8. FNV-1a over the record.

Validity applies to a metric across all sets. A reader skips a record with a bad checksum.

When a 1h window is exactly one sample wide (`width × 1000 = interval_ms`), a record holds only fields 1, 2, 3, 7, and 8. Its minimum and maximum equal the mean, and its peak is the window start. If a late sample lands in the window after it, the earlier sample moves to the empty window before it, so each window still holds one sample.

### Example size

The example host has four CPUs, one 10-bit frequency policy, interface `wlan0`, disk `mmcblk0`, 1000 points, and 5 s samples:

| File | Window | Bytes |
| --- | ---: | ---: |
| `1h.v2.bin` | 5 s | 43037 |
| `1d.v2.bin` | 87 s | 94985 |
| `7d.v2.bin` | 606 s | 99980 |
| `30d.v2.bin` | 2595 s | 108971 |
| `90d.v2.bin` | 7784 s | 111968 |
| `180d.v2.bin` | 15568 s | 114965 |
| `365d.v2.bin` | 31568 s | 117962 |

The total is 691868 bytes.

## Live snapshot: `live.v2.bin`

| Offset | Field |
| ---: | --- |
| 0 | `QUECTOPL` |
| 8 | `u32` version, points, interval_ms, publish_ms |
| 24 | `u64` generated_ms, uptime_ms, total RAM KiB |
| 48 | `u32` latest sample Unix seconds, CPU count, CPU ID bits, metric count |
| 64 | Seven `u32` window widths |
| 92 | Seven `u32` committed window starts |
| 120 | `u32` pending 1h record count |
| 124 | `u16` interface count, `u16` disk count |
| 128 | `u64` total swap KiB |
| 136 | `u32` frequency count, frequency bits, metadata bytes, service count |
| 152 | `u64` disk snapshot generated_ms |
| 160 | Payload |

The payload holds these fields, in order:

1. Device metadata.
2. The latest sample: `M` validity bits, then `V` value bits.
3. The active record for each of the seven tiers.
4. The pending 1h records.
5. The host name: a `u8` length (0–64), then the `uname` node name.
6. Service entries.
7. FNV-1a over the whole file.

### Service entries

macOS uses `user/LABEL` or `system/LABEL` as the name. Linux service names cannot contain a slash. On macOS and Windows, RSS and CPU use cover the main process and its descendants, and uptime is always the age of the main process. Windows also reports USS. Cgroup memory and the other detail fields are absent.

| Field | Encoding |
| --- | --- |
| Name length | `u8` |
| Flags | `u8`, see below |
| Name | Bytes, no terminator |
| Cgroup memory | Bytes, varint, when flag bit 3 is set |
| Uptime | Seconds, varint, when flag bit 4 is set |
| Detail | When flag bit 5 is set, see below |

A varint is unsigned base-128. The lowest 7 bits come first, and a set high bit means that more bytes follow.

| Flag bits | Meaning |
| --- | --- |
| 0–2 | State: 0 unknown, 1 inactive, 2 active, 3 failed, 4 activating, 5 deactivating, 6 reloading, 7 other |
| 3 | Cgroup memory present |
| 4 | Uptime present. Only for active and reloading services. |
| 5 | Detail present |
| 6 | OpenRC |
| 7 | Uptime is the age of the main process. Requires bit 4. |

The detail starts with a nonzero `u8` mask. Bits 0–5 select RSS, PSS, USS, PSS anonymous, PSS file, and PSS shared memory. Bit 6 selects CPU. Bit 7 is `0`. The fields that follow depend on the mask:

1. CPU use since the previous snapshot, in 0.1% steps of one CPU, as a varint, when present.
2. RSS, then PSS, each in KiB as a varint, when present.
3. USS, anonymous, file, and shared memory, when present. Each value is 17 bits: a 14-bit mantissa (0–9999), a decimal-point bit, and a 2-bit unit (KiB, MiB, GiB, or TiB).
4. Zero bits that pad the detail to a byte.

The components (bits 3–5) require PSS. A missing value takes no space.

## Capacity snapshot: `disks.v2.bin`

| Offset | Field |
| ---: | --- |
| 0 | `QUECTOPD` |
| 8 | `u32` schema version |
| 12 | `u64` generated_ms |
| 20 | `u32` row count |
| 24 | `u32` partial flags |
| 28 | Rows |

Each row has these fields:

1. `u16` source length, then a `u16` mount point length.
2. One byte: bit 0 is validity, bits 1–6 hold `capacity_bits − 1`, and bit 7 marks a read-only mount.
3. One byte: bit 0 is inode validity, and bits 1–6 hold `inode_bits − 1`. Bit 7 is `0`. A byte without the validity bit is `0`.
4. Total, used, and available KiB, each `capacity_bits` wide, when valid.
5. Total and used inodes, each `inode_bits` wide, when valid.
6. Padding to a byte.
7. Source bytes, then mount point bytes.

The file ends with FNV-1a over all earlier bytes. The capacity width comes from the total size, so a 32 GiB filesystem uses 26 bits for each value.

## Convert version 1 history

At startup, the probe converts the five v1 history files in its data directory. The hub also converts `live.v1.bin` and `disks.v1.bin` in each replica under `h/`.

- Version 1 metrics keep their values. Steal, disk metrics, OOM kills, and swap activity are unavailable in converted records.
- The 1h, 1d, 7d, 30d, and 90d files convert record for record.
- `180d.v2.bin` and `365d.v2.bin` are built from the 90d records. Means are averaged with equal weight, and minimums, maximums, and peak times carry over.
- Damaged records are skipped.
- Each file is written to a temporary name, then renamed, so an interrupted conversion restarts cleanly. A version 2 file that exists is never overwritten.
- CPUs, frequency policies, and interfaces are matched by ID or name, as in [Convert to new devices](#convert-to-new-devices).
- The probe converts only when `--interval-ms` and `--points` match the version 1 files. Otherwise it prints `quectop: v1 history has other settings; starting new history`.
- The original history files stay in place. See [Check the history](../how-to/upgrade.md#check-the-history) before removing them.

A converted replica has no disks. When the upgraded probe tracks a disk, the hub replaces the replica on connection, and the probe resends its own converted history.

## Convert to new devices

At startup, after the version 1 conversion, the probe converts version 2 history written for other devices. A device change is a different set of CPU IDs, frequency policies, frequency sources, frequency width, interfaces, or disks.

- A metric keeps its history when its CPU ID, policy ID, interface name, or disk name exists in both layouts. New devices start with gaps. Removed devices are dropped.
- A frequency above the new width's maximum is stored as that maximum.
- Each old file is hard-linked under `archive/<Unix seconds>/`, then the converted file replaces it. A numeric suffix distinguishes archives created in the same second. The probe prints `quectop: devices changed; converted history, old files in archive/`.
- `--interval-ms` and `--points` changes are not converted. Startup fails with a configuration mismatch.

The hub does not convert. It replaces the replica when the header changes, and the probe resends its converted history.
