# Install with Homebrew

Once the formulae are published, install the hub and its probe dependency together.
For the probe alone, run `brew install toxdes/tap/quectop`.

```sh
brew install toxdes/tap/quectop-hub
brew services start quectop-hub
brew services start quectop
open http://127.0.0.1:7080/
```

Run these commands as your login user. Homebrew starts both jobs now and at login.
The probe connects to the hub on `127.0.0.1:7070`. The dashboard listens on
`127.0.0.1:7080`. Each job stores its data under `$(brew --prefix)/var/lib/`
in a directory named after the formula.

Use `brew services stop quectop` and `brew services stop quectop-hub` to disable
login startup. For remote monitoring or custom arguments, use a
[user LaunchAgent](macos.md#start-at-login) with a [device key](monitor-another-machine.md).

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
