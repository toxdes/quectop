# Publish a release

Use Docker Buildx with Linux amd64 and arm64 support, Git and uv.

1. Update `VERSION`, both stable AUR recipes and [the changelog](../../CHANGELOG.md).
2. Run the local checks below and merge the release PR into `main`.
3. Push the matching signed `vX.Y.Z` tag on the merged commit. Never reuse an existing tag.
4. Review the unsigned build and approve publication in the `ci-approval` environment.

The [release workflow](../../.github/workflows/release.yml) publishes both packages
to GitHub Releases, the download bucket, APT, RPM and AUR. A manual run on
`main` validates unsigned packages without publishing. APT and RPM retain older
versions in the bucket until the GitHub backfill is verified.

## Local checks

```sh
uvx yesb@0.3.2 check
make release-packages
uvx yesb@0.3.2 lint
(cd dist && sha256sum --check SHA256SUMS)
```

`make release-binaries` builds the probe and hub together for each architecture.
`make release-packages` also packages those binaries using `Dockerfile.package`.
For local install tests run `uvx yesb@0.3.2 serve apt` or `uvx yesb@0.3.2 serve rpm`.

## Package names

| AUR package | What it installs |
| --- | --- |
| `quectop`, `quectop-hub` | Builds the tagged release from source |
| `quectop-bin`, `quectop-hub-bin` | Installs the prebuilt release |
| `quectop-git`, `quectop-hub-git` | Builds the current `main` branch |

For APT and RPM, install `quectop` on machines you want to monitor. Install `quectop-hub` on the dashboard machine. The package manager installs `quectop` as a dependency. On the AUR, any probe variant satisfies the hub dependency. For example, `yay -S quectop-bin quectop-hub-bin` installs both prebuilts.

For direct downloads, use the `quectop_VERSION_linux_ARCH.tar.gz` archive on probe machines. Version 0.1.0 uses the older name without `linux_`. Download both archives on a machine that runs both programs. Extract the archives and install the binaries from `usr/bin` in the extracted directory. See [Run quectop at boot](run-at-boot.md) to configure the services.
