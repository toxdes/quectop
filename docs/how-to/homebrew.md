# Install with Homebrew

Once the formulae are published, install the probe on a MacBook and start it as yourself:

```sh
brew install toxdes/tap/quectop
echo qt2_… | quectop up --stdin --user
```

`qt2_…` stands for the token from `quectop-hub add` on the hub.

On an always-on Mac, install the hub and its probe dependency together:

```sh
brew install toxdes/tap/quectop-hub
sudo quectop-hub up
sudo quectop-hub add macbook --advertise 127.0.0.1
```

Run the printed command to connect this Mac's probe. See
[the macOS guide](macos.md#start-the-services) for accounts and storage.

After `brew upgrade`, run `quectop down --user && quectop up --user` to start the new version,
or `sudo quectop down && sudo quectop up` for a system service. Do the same for `quectop-hub`.
Run `down` for both before uninstalling.

## Prepare a release

Build both architectures from the same tagged source on macOS. The generator
reads `VERSION`, checks each archive's executables and calculates its SHA-256.

```sh
make -B release TARGET=darwin-arm64
make -B release TARGET=darwin-amd64
python3 packaging/homebrew/generate.py --output dist/Formula
```

Upload the two `dist/quectop_<version>_darwin-*.tar.gz` files to the release
directory before updating `Formula/` in `toxdes/homebrew-tap`. The default
directory is `https://packages.toxdes.com/releases`. Override it with
`--base-url`. Generation is local and publishes nothing.

The linker applies ad hoc signatures. They provide no Developer ID or
notarization. Gatekeeper may block quarantined downloads.
