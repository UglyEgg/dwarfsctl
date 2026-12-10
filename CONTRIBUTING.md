# Contributing to DwarFSctl

DwarFSctl combines a C++ backend with KDE Plasma integration. Changes should
keep the desktop interface approachable while preserving the command-line and
D-Bus contracts used by each component.

## Supported build

Podman provides the supported, reproducible build environment:

```sh
./packaging/container-build.sh fedora   # Fedora 45; native x86-64 or ARM64
./packaging/container-build.sh debian   # Debian 13
./packaging/container-build.sh ubuntu   # Ubuntu 26.04
./packaging/container-build.sh arch     # Arch Linux, x86-64
./packaging/container-build.sh neon     # KDE neon User Edition, Ubuntu 24.04 base
```

Each command builds the complete application, runs its tests and writes a native
package under `build-out/<distribution>/`. It does not install anything on the
host. Run `./packaging/test-package.sh <distribution>` to install that package
inside a disposable matching container and exercise the installed payload.
Fedora defaults to the host architecture. CI builds and tests x86-64 and ARM64
packages. ARM64 is a preview awaiting native Plasma verification.

For an already provisioned Fedora, Debian or Ubuntu development environment:

```sh
stage_root=$(mktemp -d)
./packaging/build-all.sh build/native "$stage_root/payload"
./packaging/package.sh "$stage_root/payload" build-out/native
```

Use the container path for Arch; it also supplies and stages the pinned header
dependency that is absent from Arch's official repositories.

`just guard` runs the fast architecture checks. `just docs` validates repository
links and renders the manual. The full distribution build remains the release
gate because it exercises the bundled DwarFS engine and KDE components together.

## Architecture

- `cpp/cli/` implements the public CLI, configuration, locking and JSON output.
- `cpp/reader/` builds the private engine from checksum-pinned DwarFS source.
- `kde/kf6-plugin/` provides Dolphin actions and the Properties extension.
- `kde/tray/` owns mount state, settings and the session D-Bus service.
- `kde/manager/` provides the additive standalone image-management workspace;
  it reuses the Dolphin and tray components and does not own mount state.
- `kde/kio-worker/` exposes read-only `dwarfs:` locations.
- `kde/thumbnailer/` and `kde/mime/` provide file previews and identification.
- `packaging/` contains container builds and native package assembly.

All image operations pass through `dwarfsctl`. KDE components do not parse the
configuration file, reproduce DwarFS option tables or invoke a shell. Mount and
unmount requests use the tray's Mounts1 service; the tray is the only process
that changes mount state.

The [command manual](man/dwarfsctl.1) defines the compatibility policy for
the CLI, settings, profiles and images. Preserve documented commands, exit
codes and JSON fields, as well as the [Mounts1 interface](docs/DBUS_API.md).
Update the corresponding contract tests when extending those interfaces.

## Tests

The main checks are:

- `tests/cli/contracts.py` for the installed CLI surface
- `tests/cli/reader_contracts.py` for real images and extraction
- component CTest suites under `kde/`
- `tests/dbus_contract_check.sh` for the Mounts1 boundary
- `tests/guards.py` for cross-component architecture rules
- `tests/docs_check.py` for public repository links and documentation boundaries

Documentation-only changes to the README, contributor/security guides, Mounts1
reference, packaging guide, screenshots and badges run the fast documentation
checks. Native package builds and CodeQL keep their required check names but
report that no validation is needed. Other changes run the complete matrix;
this includes workflow changes and embedded documents such as `CHANGELOG.md`.
Manual CI runs and scheduled CodeQL scans always perform full validation.

Interactive FUSE and Dolphin behavior must also be checked in a real Plasma
session before a public release. Container tests cannot establish that Plasma
has discovered plugins, MIME data, icons or the session mount service.

Release manifests are signed with the GPG key published as
`RELEASE_SIGNING_KEY.asc`. The full fingerprint is
`60C38F37374C2B51BE7CA8CC698CE0575AED79AA`. SSH keys used to access Git remotes
are not release-signing keys.

## Source and licensing

DwarFS 0.15.10 is downloaded from its upstream release using the checksum in the
build scripts. Packages ship the exact source archive and applicable licenses.
Before changing the pin, review upstream's format and codec compatibility,
licenses and supported options. Run the [reference image tests](tests/reader/run.sh)
and compare the packaged candidate with the preceding DwarFSctl release. Check
reading and extraction in each direction supported by upstream, and include any
upstream limits that affect users in the release notes. Check that saved
preferences and profiles still load and that changed upstream options are
reported during profile validation.

Keep SPDX headers and third-party notices intact. New dependencies must be
compatible with GPL-3.0-or-later redistribution on every supported distribution.

## Submitting changes

Keep commits focused and describe the behavior a reviewer should observe. Include
the narrow test that exercises the change and run the appropriate complete
distribution build before proposing a release. User-facing text should describe
tasks and outcomes; implementation history belongs in commits and pull requests,
not product documentation.

## Desktop translations

DwarFS Utility and the tray use the same KDE translation domain. Run
`podir=/absolute/output/path ./Messages.sh` with GNU gettext to extract
`dwarfsctl.pot`. Put a translated catalog at `po/<language>/dwarfsctl.po`.
With gettext installed, building and installing either desktop component
compiles and installs the catalog into the system locale directory. The source
archive includes the catalogs when supplied by the translation workflow.

## KDE Invent and KDE neon

The Invent configuration uses KDE's repository validation templates and includes
a source build job for the KDE neon Unstable container. The local build
procedure below is also useful before a hosted pipeline or neon package build. Inside the official KDE neon Unstable
container, run `bash packaging/neon-dependencies.sh` as root to install the
build dependencies. On the Ubuntu 24.04 base this also installs a
checksum-pinned fmt build, since the system fmt is older than DwarFS
requires. Use GCC 14 for the DwarFS engine’s C++23 standard-library support:

```sh
stage_root=$(mktemp -d)
CC=gcc-14 CXX=g++-14 DWARFSCTL_DWARFS_ARCHIVE=/absolute/path/to/dwarfs-0.15.10.tar.xz \
  bash packaging/build-all.sh build/neon "$stage_root/payload"
```

The supplied archive must match the pinned SHA-256. Leave the variable unset
for the standard checksum-verified upstream download. After the dependencies
and pinned archive are available, the build and desktop tests can run
without network access.
