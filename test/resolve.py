#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["noiseprotocol==0.3.1"]
# ///
"""Probe hub-name lookup, hermetic: runs in user, network and mount namespaces
with a fake /etc/hosts, /etc/resolv.conf and DNS server."""
import argparse
from pathlib import Path
import select
import shlex
import socket
import struct
import subprocess
import sys
import tempfile
import threading

from hub import Hub, ROOT, free_port, wait

# Line 2 overflows the 4 KiB reader; its tail must not be read as an entry.
HOSTS = ('# comment\n' + '1.1.1.1 ' + 'x' * 4088 + ' 10.9.9.9 from-hosts\n'
         '127.0.0.1\tlocalhost  from-hosts # trailing comment\n'
         '::1 six-hosts\n'
         '127.0.0.1 last-line-no-newline')
# Lookups start at the IPv6 nameserver. The second refuses (nothing listens).
# The last line has no newline. The 7 lands where its address ends in the buffer.
RESOLV = '#' * 20 + '7\nsearch example.test\nnameserver ::1\nnameserver 127.0.0.3\nnameserver 127.0.0.1'


class Dns:
    """A and AAAA answers via a CNAME and compression pointers, on 127.0.0.1
    and ::1. No records of the asked type is NODATA; silent for slow.test."""

    def __init__(self, names):
        self.names, self.queries, self.families = names, [], set()
        for family, host in ((socket.AF_INET, '127.0.0.1'), (socket.AF_INET6, '::1')):
            sock = socket.socket(family, socket.SOCK_DGRAM)
            sock.bind((host, 53))
            threading.Thread(target=self.serve, args=(sock,), daemon=True).start()

    def serve(self, sock):
        while True:
            query, peer = sock.recvfrom(512)
            self.families.add(sock.family)
            end = 12
            while query[end]:
                end += query[end] + 1
            labels, at = [], 12
            while query[at]:
                labels.append(query[at + 1:at + 1 + query[at]].decode())
                at += query[at] + 1
            name = '.'.join(labels).lower()
            self.queries.append(name)
            if name == 'slow.test':
                continue
            question = query[12:end + 5]
            kind = struct.unpack_from('>H', query, end + 1)[0]
            listed = self.names.get(name)
            family = socket.AF_INET6 if kind == 28 else socket.AF_INET
            address = next((a for a in ([listed] if isinstance(listed, str) else listed or [])
                            if (':' in a) == (kind == 28)), None)
            header = query[:2] + struct.pack('>HHHHH', 0x8183 if listed is None else 0x8180, 1,
                                             2 if address else 0, 0, 0)
            answers = b''
            if address:
                alias, data = b'\x04real\xc0\x0c', socket.inet_pton(family, address)
                answers = (struct.pack('>HHHIH', 0xc00c, 5, 1, 60, len(alias)) + alias +
                           struct.pack('>HHHIH', 0xc00c + 12 + len(question), kind, 1, 60, len(data)) + data)
            sock.sendto(header + question + answers, peer)


def bind_file(contents, target, directory):
    path = directory / Path(target).name
    path.write_text(contents)
    subprocess.run(['mount', '--bind', str(path), target], check=True)


def run_probe(probe_command, directory, hub, target, connects=True):
    data = directory / ('probe-' + target.replace(':', '-'))
    probe = subprocess.Popen(probe_command + [
        '--data-dir', str(data), '--interval-ms', '100', '--publish-ms', '200',
        '--interface', 'lo', '--hub', target], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    try:
        if connects:
            wait(lambda: hub.alive() and [r for r in hub.hosts() if r[1] == '1'], f'{target} not connected')
        return probe, data
    except BaseException:
        probe.kill()
        raise


def stop(probe, hub):
    probe.terminate()
    probe.wait(timeout=5)
    error = probe.stderr.read()
    assert not error, error
    wait(lambda: not [r for r in hub.hosts() if r[1] == '1'], 'disconnect not listed')


def inside(probe_command, hub_command):
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    with tempfile.TemporaryDirectory(prefix='quectop-resolve-') as temporary:
        root = Path(temporary)
        bind_file(HOSTS, '/etc/hosts', root)
        bind_file(RESOLV, '/etc/resolv.conf', root)
        dns = Dns({'hub.example.test': '127.0.0.1'})
        hub = Hub(hub_command, root / 'hub')
        hub.start()
        port = hub.probes

        for target in (f'From-Hosts:{port}', f'last-line-no-newline:{port}'):
            stop(run_probe(probe_command, root, hub, target)[0], hub)
        assert not dns.queries, f'/etc/hosts names reached DNS: {dns.queries}'

        probe, _ = run_probe(probe_command, root, hub, f'HUB.Example.Test.:{port}')
        assert dns.queries == ['hub.example.test'], dns.queries
        dns.names['hub.example.test'] = '192.0.2.1'
        hub.stop()
        hub.start()
        wait(lambda: select.select([probe.stderr], [], [], 0)[0], 'probe did not reject a non-loopback resolution')
        assert b'outside loopback needs a nonzero device key' in probe.stderr.readline()
        assert not [r for r in hub.hosts() if r[1] == '1']
        dns.names['hub.example.test'] = '127.0.0.1'
        wait(lambda: [r for r in hub.hosts() if r[1] == '1'], 'did not reconnect')
        assert dns.queries.count('hub.example.test') >= 3, 'reconnect did not look the name up again'
        stop(probe, hub)

        # IPv6: a literal, /etc/hosts, AAAA only, and A refused before AAAA.
        hub6 = Hub(hub_command, root / 'hub6', http=False, bind='[::1]')
        hub6.start()
        dns.names.update({'six.example.test': '::1', 'dual.example.test': ['127.0.0.1', '::1']})
        for target in ('[::1]', 'six-hosts', 'six.example.test', 'dual.example.test'):
            stop(run_probe(probe_command, root, hub6, f'{target}:{hub6.probes}')[0], hub6)
        assert dns.queries.count('dual.example.test') == 2, dns.queries
        assert socket.AF_INET6 in dns.families, 'no lookup used the IPv6 nameserver'
        hub6.stop()

        # Failed and unanswered lookups retry with backoff and never stall sampling.
        for name in ('missing.test', 'slow.test'):
            probe, data = run_probe(probe_command, root, hub, f'{name}:{port}', connects=False)
            try:
                wait(lambda: dns.queries.count(name) >= 2, f'{name} not retried', 20)
                live = data / 'live.v2.bin'
                wait(live.exists, 'no snapshot')
                before = struct.unpack_from('<Q', live.read_bytes(), 24)[0]
                wait(lambda: struct.unpack_from('<Q', live.read_bytes(), 24)[0] > before, 'sampling stalled')
                assert not [r for r in hub.hosts() if r[1] == '1']
            finally:
                stop(probe, hub)
        assert socket.AF_INET in dns.families, 'retries never reached the last nameserver'
        hub.stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', default=str(ROOT / 'quectop'), help='probe command')
    parser.add_argument('--hub', default=str(ROOT / 'quectop-hub'), help='hub command')
    parser.add_argument('--inside', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.inside:
        inside(shlex.split(args.probe) + ['run'], shlex.split(args.hub) + ['run'])
        return
    for bad in ('bad name:7070', 'a..b:7070', 'host:0', 'host', ':7070', 'x' * 64 + '.test:1',
                '::1:7070', '[::1:7070', '[::g]:1', '[1:2:3:4:5:6:7:8:9]:1', '[1::2::3]:1',
                '[fe80::1%lo]:1', '[1.2.3.4]:1', '[]:1'):
        result = subprocess.run(shlex.split(args.probe) + ['run'] + ['--hub', bad], capture_output=True, timeout=5)
        assert result.returncode == 1 and b'--hub needs HOST:PORT' in result.stderr, bad
    subprocess.run(['unshare', '-rnm', sys.executable, __file__, '--inside',
                    '--probe', args.probe, '--hub', args.hub], check=True)
    print('resolve: /etc/hosts (comments, overlong and unterminated lines), DNS via CNAME and '
          'compression, case and trailing dot, nameserver failover, IPv6 literals, hosts, AAAA, '
          'nameservers and family fallback, lookup on every reconnect, '
          'failed and unanswered lookups without stalled sampling, and invalid names passed')


if __name__ == '__main__':
    main()
