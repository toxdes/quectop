#!/usr/bin/env python3
"""Check v1 to v2 conversion on the probe and the hub against known records, and
conversion of v2 history when the probe's devices change."""
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
SPANS = (3600, 86400, 604800, 2592000, 7776000, 15552000, 31536000)
V1 = ('1h', '1d', '7d', '30d', '90d')
V2 = V1 + ('180d', '365d')


def fnv(data, value=2166136261):
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


class Bits:
    def __init__(self):
        self.value = self.size = 0

    def put(self, value, bits):
        assert 0 <= value < 1 << bits, (value, bits)
        self.value |= value << self.size
        self.size += bits

    def bytes(self, length):
        return self.value.to_bytes(length, 'little')


def reader(data):
    packed = int.from_bytes(data, 'little')

    def read(bits):
        nonlocal packed
        value = packed & ((1 << bits) - 1)
        packed >>= bits
        return value
    return read


def width(points, interval, tier):
    w = (SPANS[tier] + points - 2) // (points - 1)
    return max(w, (interval + 999) // 1000) if tier == 0 else w


def step(interval):
    """v2 peak offsets count whole seconds of the sample interval."""
    return 1 if interval < 2000 else interval // 1000


class Shape:
    """Metric widths and index ranges for v1 (drives None) or v2. v1 records start
    with the window start and keep peak offsets in seconds; v2 records start with
    the window index and count peak offsets in steps."""

    def __init__(self, cores, frequencies, frequency_bits, interfaces, drives=None):
        self.cores, self.frequencies, self.frequency_bits = cores, frequencies, frequency_bits
        self.interfaces, self.drives, self.v1 = interfaces, drives, drives is None
        if self.v1:
            self.widths = ((10,) * (cores + 9) + (12,) + (frequency_bits,) * frequencies +
                           (14,) * (2 * interfaces))
            self.memory = cores + 7
        else:
            self.widths = ((10,) * (cores + 8 + drives) + (4, 10, 10, 12) + (frequency_bits,) * frequencies +
                           (14,) * (2 * (interfaces + drives) + 1) + (9,) * drives)
            self.memory = cores + 9 + drives
        self.small = self.memory + 3 + frequencies
        self.metrics = len(self.widths)

    def index_bits(self, w):
        return 32 if self.v1 else (0xFFFFFFFF // w).bit_length()

    def offset_bits(self, w, interval):
        return max(1, ((w - 1) // (1 if self.v1 else step(interval))).bit_length())

    def record_bytes(self, w, interval, single=False):
        bits = self.index_bits(w) + self.metrics + sum(self.widths)
        if not single:
            bits += (sum(self.widths) + sum(self.widths[self.memory:self.small])
                     + self.metrics * self.offset_bits(w, interval))
        return (bits + 7) // 8 + 4

    def encode(self, w, interval, start, valid, mean, low, high, peak, single=False):
        assert self.v1
        b = Bits()
        b.put(start, 32)
        for v in valid:
            b.put(v, 1)
        for k, bits in enumerate(self.widths):
            b.put(mean[k], bits)
        if not single:
            for k in range(self.memory, self.small):
                b.put(low[k - self.memory], self.widths[k])
            for k, bits in enumerate(self.widths):
                b.put(high[k], bits)
            for p in peak:
                b.put(p, self.offset_bits(w, interval))
        size = self.record_bytes(w, interval, single)
        body = b.bytes(size - 4)
        return body + struct.pack('<I', fnv(body))

    def decode(self, data, w, interval, single=False):
        """Returns peak offsets in seconds."""
        if not any(data[:4]):
            return None
        assert fnv(data[:-4]) == struct.unpack_from('<I', data, len(data) - 4)[0]
        read = reader(data[:-4])
        start = read(32) if self.v1 else read(self.index_bits(w)) * w
        valid = [read(1) for _ in self.widths]
        mean = [read(bits) for bits in self.widths]
        if single:
            return start, valid, mean, None, None, None
        low = [read(self.widths[k]) for k in range(self.memory, self.small)]
        high = [read(bits) for bits in self.widths]
        seconds = 1 if self.v1 else step(interval)
        peak = [read(self.offset_bits(w, interval)) * seconds for _ in self.widths]
        return start, valid, mean, low, high, peak


def header(version, tier, points, interval, record_bytes, shape, id_bits, metadata):
    h = bytearray(64)
    h[:8] = b'QUECTOPH'
    struct.pack_into('<IIIIIII', h, 8, version, points, SPANS[tier], width(points, interval, tier),
                     interval, record_bytes, tier)
    struct.pack_into('<IIII', h, 36, shape.cores, shape.metrics, 64 + len(metadata), id_bits)
    if version == 1:
        struct.pack_into('<I', h, 52, shape.interfaces)
    else:
        struct.pack_into('<HH', h, 52, shape.interfaces, shape.drives)
    struct.pack_into('<HB', h, 56, shape.frequencies, shape.frequency_bits)
    struct.pack_into('<I', h, 60, fnv(bytes(metadata), fnv(bytes(h[:60]))))
    return bytes(h)


def v1_to_v2(k, shape2):
    """v2 inserts steal after iowait, then drive busy and OOM kills before memory."""
    c = shape2.cores
    return k if k < c + 4 else k + 1 if k < c + 7 else k + 2 + shape2.drives


def rate(code):
    return (code & 1023) * 1000 ** ((code >> 12) & 3) * 1000 // 10 ** ((code >> 10) & 3)


def pack_rate(milli):
    """network_pack in layout.h."""
    factor, unit = 1000, 0
    while unit < 3 and milli // factor >= 1000:
        factor *= 1000
        unit += 1
    while True:
        integer = milli // factor
        decimals = 0 if integer >= 100 else 1 if integer >= 10 else 2
        divisor = factor // 10 ** decimals
        mantissa = milli // divisor + (milli % divisor >= (divisor + 1) // 2)
        if mantissa <= 999:
            return mantissa | decimals << 10 | unit << 12
        if decimals:
            decimals -= 1
            divisor = factor // 10 ** decimals
            mantissa = milli // divisor + (milli % divisor >= (divisor + 1) // 2)
            if mantissa <= 999:
                return mantissa | decimals << 10 | unit << 12
        if unit == 3:
            return 999 | 3 << 12
        factor *= 1000
        unit += 1


def sample_values(shape, seed):
    """Valid v1 codes that differ per seed."""
    values = []
    for k, bits in enumerate(shape.widths):
        if bits == 14:
            values.append(pack_rate((seed * 7919 + k * 104729) * 1000))
        elif bits == 12:
            values.append(2048 + 300 + seed)
        else:
            values.append((seed * 37 + k * 11) % min(1001, 1 << bits))
    return values


def write_rings(directory, shape, points, interval, id_bits, metadata, records):
    """records: tier -> list of (start, seed); returns the encoded fields."""
    fields = {}
    for tier, name in enumerate(V1):
        w = width(points, interval, tier)
        size = shape.record_bytes(w, interval)
        ring = bytearray((points - 1) * size)
        for start, seed in records.get(tier, ()):
            mean = sample_values(shape, seed)
            high = sample_values(shape, seed + 1)
            low = sample_values(shape, seed + 2)[shape.memory:shape.small]
            peak = [(seed + k) % w for k in range(shape.metrics)]
            valid = [1] * shape.metrics
            fields[tier, start] = (valid, mean, low, high, peak)
            slot = start // w % (points - 1)
            ring[slot * size:(slot + 1) * size] = shape.encode(w, interval, start, valid, mean, low, high, peak)
        data = header(1, tier, points, interval, size, shape, id_bits, metadata) + metadata + ring
        (directory / f'{name}.v1.bin').write_bytes(data)
    return fields


def write_snapshots(directory, shape, points, interval, id_bits, metadata, services, mounts):
    """v1 live and disks files; both exceed the hub's 64 KiB scan buffer."""
    latest = Bits()
    for _ in range(shape.metrics):
        latest.put(1, 1)
    for code, bits in zip(sample_values(shape, 3), shape.widths):
        latest.put(code, bits)
    active = b''.join(bytes(shape.record_bytes(width(points, interval, tier), interval))
                      for tier in range(len(V1)))
    entries = b''.join(bytes([len(name), 2]) + name for name in services)
    live = (b'QUECTOPL' + struct.pack('<4I3Q4I', 1, points, interval, 30000, 1700000000000, 1000, 1024,
                                       1700000000, shape.cores, id_bits, shape.metrics)
            + struct.pack('<5I', *(width(points, interval, tier) for tier in range(len(V1))))
            + bytes(20) + struct.pack('<2IQ4IQ', 0, shape.interfaces, 512, shape.frequencies,
                                      shape.frequency_bits, len(metadata), len(services), 1700000000000)
            + metadata + latest.bytes((shape.metrics + sum(shape.widths) + 7) // 8) + active
            + bytes([7]) + b'retired' + entries)
    (directory / 'live.v1.bin').write_bytes(live + struct.pack('<I', fnv(live)))
    rows = b''
    for source, mount in mounts:
        capacity = Bits()
        for value in (1000, 600, 300):
            capacity.put(value, 10)
        rows += struct.pack('<2HB', len(source), len(mount), 1 | 9 << 1) + capacity.bytes(4) + source + mount
    disks = b'QUECTOPD' + struct.pack('<IQ2I', 1, 1700000000000, len(mounts), 0) + rows
    (directory / 'disks.v1.bin').write_bytes(disks + struct.pack('<I', fnv(disks)))
    return live


SNAPSHOT_CHECK = r'''
const fs=require('fs'),api=require('./web/codec.js'),[dir,services,mounts]=process.argv.slice(-3);
const read=name=>{const b=fs.readFileSync(dir+'/'+name);return b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength);};
const live=api.decodeLive(read('live.v2.bin')),disks=api.decodeDisks(read('disks.v2.bin'));
if(live.hostname!=='retired'||live.services.length!==Number(services)||live.services.at(-1).status!==2)throw Error('live services');
if(live.latest[live.format.steal]!==null||live.latest[live.format.temp]!==30.3||live.active.length!==7)throw Error('live values');
if(disks.rows.length!==Number(mounts)||disks.rows.some(r=>r.inodes!==null||r.readOnly||r.used!==600*1024))throw Error('disk rows');
'''


def read_v2(directory, shape, points, interval, metadata, id_bits):
    rows = {}
    for tier, name in enumerate(V2):
        w = width(points, interval, tier)
        single = tier == 0 and w * 1000 == interval
        size = shape.record_bytes(w, interval, single)
        data = (directory / f'{name}.v2.bin').read_bytes()
        assert data[:64] == header(2, tier, points, interval, size, shape, id_bits, metadata), name
        assert data[64:64 + len(metadata)] == metadata, name
        assert len(data) == 64 + len(metadata) + (points - 1) * size, name
        for slot in range(points - 1):
            at = 64 + len(metadata) + slot * size
            row = shape.decode(data[at:at + size], w, interval, single)
            if row:
                assert row[0] // w % (points - 1) == slot
                rows[tier, row[0]] = row
    return rows


def check_mapping(fields, rows, v1, v2, single_1h, interval):
    seconds = step(interval)
    for (tier, start), (valid, mean, low, high, peak) in fields.items():
        got = rows.pop((tier, start))
        _, valid2, mean2, low2, high2, peak2 = got
        for k in range(v1.metrics):
            j = v1_to_v2(k, v2)
            assert valid2[j] == valid[k] and mean2[j] == mean[k], (tier, k)
            if not (tier == 0 and single_1h):
                assert high2[j] == high[k] and peak2[j] == peak[k] // seconds * seconds, (tier, k)
        mapped = {v1_to_v2(k, v2) for k in range(v1.metrics)}
        assert all(not valid2[j] for j in range(v2.metrics) if j not in mapped), tier
        if not (tier == 0 and single_1h):
            assert low2 == low, tier
    return rows


def check_merges(fields, rows, v1, v2, points, interval):
    """180d and 365d windows merge the 90d records they cover."""
    assert not any(tier in (1, 2, 3, 4) for tier, _ in rows), rows.keys()
    for tier in (5, 6):
        w = width(points, interval, tier)
        groups = {}
        for (source, start), row in fields.items():
            if source == 4:
                groups.setdefault(start // w * w, []).append((start, row))
        assert len(groups) == sum(1 for key in rows if key[0] == tier), tier
        for window, members in groups.items():
            _, valid2, mean2, low2, high2, peak2 = rows[tier, window]
            for k in range(v1.metrics):
                j = v1_to_v2(k, v2)
                is_rate = v1.widths[k] == 14
                means = [(rate(r[1][k]) if is_rate else r[1][k]) for _, r in members]
                expected = (sum(means) + len(means) // 2) // len(means)
                assert mean2[j] == (pack_rate(expected) if is_rate else expected), (tier, k)
                key = (lambda item: rate(item[1][3][k])) if is_rate else (lambda item: item[1][3][k])
                best_start, best = max(members, key=key)
                assert high2[j] == best[3][k], (tier, k)
                seconds = best_start - window + best[4][k]
                assert seconds < w and peak2[j] == seconds // step(interval) * step(interval), (tier, k)
            for i in range(len(low2)):
                assert low2[i] == min(r[2][i] for _, r in members), (tier, i)


def hub_case(root, hub):
    data = root / 'hub'
    host = data / 'h' / 'old'
    host.mkdir(parents=True)
    (data / 'hosts.txt').write_text('old\t0\tretired\n')
    v1 = Shape(2, 1, 11, 1)
    v2 = Shape(2, 1, 11, 1, 0)
    points, interval, id_bits = 1000, 5000, 1
    ids = Bits()
    for value in (0, 1, 0, 1):  # CPU IDs, then the policy's CPU and its flag
        ids.put(value, 1)
    metadata = ids.bytes(1) + bytes([4]) + b'eth0'
    base = 1700000000 // 15568 * 15568
    records = {0: [(1700000000 // 5 * 5 + 5 * i, i) for i in range(3)],
               1: [(1700000000 // 87 * 87, 7)],
               4: [(base + 7784 * i, 20 + i) for i in range(5)] + [(base - 7784 * 40, 9)]}
    fields = write_rings(host, v1, points, interval, id_bits, metadata, records)
    # A damaged record is skipped, not converted.
    damaged = host / '1d.v1.bin'
    raw = bytearray(damaged.read_bytes())
    w = width(points, interval, 1)
    slot = (1700000000 // 87 * 87 + 87) // w % (points - 1)
    start = 64 + len(metadata) + slot * v1.record_bytes(w, interval)
    raw[start:start + 4] = struct.pack('<I', 1700000000 // 87 * 87 + 87)
    damaged.write_bytes(bytes(raw))
    services = [b's%03d-' % i + b'x' * 200 for i in range(400)]
    mounts = [(b'/dev/sd%04d' % i, b'/srv/' + b'm' * 60 + b'%04d' % i) for i in range(1200)]
    live = write_snapshots(host, v1, points, interval, id_bits, metadata, services, mounts)
    assert len(live) > 65536 and (host / 'disks.v1.bin').stat().st_size > 65536
    run_hub(hub, data)
    subprocess.run(['bun', '-e', SNAPSHOT_CHECK, str(host), str(len(services)), str(len(mounts))],
                   cwd=ROOT, check=True)
    rows = read_v2(host, v2, points, interval, metadata, id_bits)
    rows = check_mapping({k: v for k, v in fields.items()}, rows, v1, v2, True, interval)
    check_merges(fields, rows, v1, v2, points, interval)
    for name in V1:
        assert (host / f'{name}.v1.bin').exists()
    # Converting again changes nothing.
    names = V2 + ('live', 'disks')
    before = {name: (host / f'{name}.v2.bin').read_bytes() for name in names}
    run_hub(hub, data)
    assert before == {name: (host / f'{name}.v2.bin').read_bytes() for name in names}


def run_hub(hub, data):
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        port = s.getsockname()[1]
    process = subprocess.Popen([hub, 'run', '--data-dir', str(data), '--probes', f'127.0.0.1:{port}'],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and not (data / 'index.html').exists():
        time.sleep(0.02)
    time.sleep(0.2)
    process.terminate()
    _, stderr = process.communicate(timeout=10)
    assert not stderr, stderr


def probe_case(root, probe):
    """Rewrites v2 history from this machine as v1, then converts it back."""
    first = root / 'first'
    process = subprocess.Popen([probe, 'run', '--data-dir', str(first), '--interval-ms', '5000'],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and not (first / 'live.v2.bin').exists():
        time.sleep(0.02)
    process.terminate()
    process.communicate(timeout=10)
    live = (first / 'live.v2.bin').read_bytes()
    cores, id_bits = struct.unpack_from('<II', live, 52)
    interfaces, drives = struct.unpack_from('<HH', live, 124)
    frequencies, frequency_bits, metadata_bytes = struct.unpack_from('<III', live, 136)
    metadata = live[160:160 + metadata_bytes]
    names, at = [], (cores * id_bits + frequencies * (id_bits + 1) + 7) // 8
    for _ in range(interfaces + drives):
        names.append(at)
        at += 1 + metadata[at]
    v1_metadata = metadata[:names[interfaces]] if drives else metadata
    v1 = Shape(cores, frequencies, frequency_bits, interfaces)
    v2 = Shape(cores, frequencies, frequency_bits, interfaces, drives)
    data = root / 'probe'
    data.mkdir()
    now = int(time.time())
    fields = write_rings(data, v1, 1000, 5000, id_bits, v1_metadata,
                         {1: [(now // 87 * 87 - 87 * 3, 3)], 4: [(now // 7784 * 7784 - 7784, 4)]})
    process = subprocess.Popen([probe, 'run', '--data-dir', str(data), '--interval-ms', '5000'],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and not (data / 'live.v2.bin').exists():
        time.sleep(0.02)
    process.terminate()
    _, stderr = process.communicate(timeout=10)
    assert stderr == b'quectop: converted v1 history\n', stderr
    rows = read_v2(data, v2, 1000, 5000, metadata, id_bits)
    rows = check_mapping(fields, rows, v1, v2, True, 5000)
    check_merges(fields, rows, v1, v2, 1000, 5000)
    # Other settings start fresh and leave v1 alone.
    other = root / 'other'
    other.mkdir()
    write_rings(other, v1, 1000, 5000, id_bits, v1_metadata, {})
    stderr = run_probe(probe, other, '--interval-ms', '1000')
    assert stderr == b'quectop: v1 history has other settings; starting new history\n', stderr
    assert not (other / 'archive').exists()


def run_probe(probe, directory, *options, seconds=0):
    """Runs the probe until it publishes, plus seconds; returns its stderr."""
    live = directory / 'live.v2.bin'
    before = live.read_bytes() if live.exists() else None
    process = subprocess.Popen([probe, 'run', '--data-dir', str(directory), *options],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and (not live.exists() or live.read_bytes() == before):
        time.sleep(0.02)
    time.sleep(seconds)
    process.terminate()
    _, stderr = process.communicate(timeout=10)
    return stderr


RELAYOUT_CHECK = r'''
const fs=require('fs'),api=require('./web/codec.js'),[dir,since]=process.argv.slice(-2);
const read=name=>{const b=fs.readFileSync(dir+'/'+name);return b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength);};
const live=api.decodeLive(read('live.v2.bin')),rows=api.decodeHistory(read('1h.v2.bin'),0,live);
const old=rows.filter(r=>r.start<Number(since)*1000);
// The first window lacks CPU shares, which need a baseline sample.
if(live.interfaceNames.includes('lo')||!old.length||old.some(r=>r.mean[live.format.memory]==null)||!old.some(r=>r.mean[live.format.overall]!=null))
  throw Error('history before the change: '+old.length+' of '+rows.length);
'''


def relayout_case(root, probe):
    """A changed device layout converts v2 history and archives the old rings."""
    data = root / 'relayout'
    options = ('--interval-ms', '1000', '--publish-ms', '1000')
    assert run_probe(probe, data, *options, '--interface', 'lo', seconds=9) == b''
    old = {name: (data / f'{name}.v2.bin').read_bytes() for name in V2}
    outside = root / 'outside'
    outside.mkdir()
    archive = data / 'archive'
    archive.symlink_to(outside)
    failed = subprocess.run([probe, 'run', '--data-dir', data, *options],
                            capture_output=True, timeout=5)
    assert failed.returncode == 1 and not list(outside.iterdir())
    assert old == {name: (data / f'{name}.v2.bin').read_bytes() for name in V2}
    archive.unlink()
    archive.mkdir()
    changed = int(time.time())
    reserved = {archive / str(changed + i) for i in range(30)}
    for path in reserved:
        path.mkdir()
    stderr = run_probe(probe, data, *options)
    for path in reserved:
        path.rmdir()
    assert stderr == b'quectop: devices changed; converted history, old files in archive/\n', stderr
    archives = list((data / 'archive').iterdir())
    assert len(archives) == 1
    assert old == {name: (archives[0] / f'{name}.v2.bin').read_bytes() for name in V2}
    subprocess.run(['bun', '-e', RELAYOUT_CHECK, str(data), str(changed)], cwd=ROOT, check=True)
    # The same devices again convert nothing.
    assert run_probe(probe, data, *options) == b''
    assert list((data / 'archive').iterdir()) == archives


def main():
    with tempfile.TemporaryDirectory(prefix='quectop-convert-') as directory:
        root = Path(directory)
        hub_case(root, ROOT / 'quectop-hub')
        probe_case(root, ROOT / 'quectop')
        relayout_case(root, ROOT / 'quectop')
    print('conversion: v1 field mapping, 1h single-sample records, 180d/365d merges, '
          'damaged records, oversized hub snapshots, idempotence, other settings, '
          'and device layout changes with archives passed')


if __name__ == '__main__':
    main()
