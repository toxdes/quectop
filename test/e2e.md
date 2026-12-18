# Four-machine Quectop lab

Use a Linux host with KVM, libvirt, QEMU, xorriso, OpenSSH, curl, iproute2 and Python 3.11+. The session QEMU bridge helper must allow access to the active default network on virbr0. Use a trusted lab network. The guests can reach the internet and other machines on that bridge.

From the checkout, run:

```sh
make release-packages
python3 test/e2e.py create
python3 test/e2e.py install
python3 test/e2e.py status
```

Open the QEMU/KVM user session in virt-manager. The Debian hub and Ubuntu, Fedora and Alpine probes use 3 GiB of configured RAM in total. Each disk is a disposable overlay. Images are pinned by digest under ~/.cache/quectop-lab. When an upstream image changes, verify its new checksum before updating the pin.

## Manual walkthrough

1. Run `python3 test/e2e.py ssh hub`. Run `quectop-hub up` and `quectop-hub admin enable`. Save the key and exit SSH.
2. Run `python3 test/e2e.py tunnel` and leave it running. Visit http://localhost:3000 and sign in.
3. Open **Settings**. Under **Devices**, add web1, web2 and web3 one at a time. Use the hub IP from status with port 7070.
4. For each device, run `python3 test/e2e.py ssh web1` with its name. Run `quectop up`, paste only the single-use token from the command and exit.
5. Run `python3 test/e2e.py verify`. Check that boards, ordering and names survive a reload in a second signed-in browser. Revoke one device and check that only its connection drops.

## Automated walkthrough

Run `python3 test/e2e.py smoke` on a fresh installation with port 3000 free. It uses the dashboard HTTP API over SSH, enrolls all three probes, checks board storage and revokes web3. It discards the admin key. Rotate it on the hub to sign in afterwards.

These tests install unsigned local packages directly. They do not verify repository trust or a package manager upgrade from a previous release.

## Cleanup

Stop any tunnel first. Run `python3 test/e2e.py reset` followed by `python3 test/e2e.py install` for a fresh walkthrough. Run `python3 test/e2e.py destroy` to remove the lab. Both commands discard all lab state including keys and history. Cached base images remain.
