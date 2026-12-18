# Packaging

Build a native package in its matching container:

```sh
./packaging/container-build.sh fedora   # or debian, ubuntu, arch, neon
```

Artifacts are written to `build-out/<distribution>/`. The build includes the
CLI, private engine, Plasma tray, Dolphin extensions, KIO worker, thumbnailer,
MIME data, icons, configuration, manual, source and license material.

The pinned DwarFS build applies `patches/dwarfs-0.15.10-selected-directories.patch`
to preserve empty directories during selected extraction. The option defaults
to upstream behavior and is enabled only by the selected-extraction wrapper.
The build also applies `patches/dwarfs-0.15.10-extraction-names.patch` to reject
unsafe stored filename components on every extraction path.
The build applies `patches/dwarfs-0.15.10-build-metrics.patch` for live writer
counters. The package includes these patches beside the original DwarFS source
archive.

Fedora builds target release 45 and default to the host CPU architecture. The
Fedora build targets are x86-64 and ARM64, and CI builds and installs both. The
ARM64 package is a preview awaiting native Plasma verification. `FEDORA_RELEASE` and `FEDORA_ARCH` are explicit automation overrides, not
an assurance that arbitrary releases or architectures are supported.

Run the installed-package smoke test without changing the host:

```sh
./packaging/test-package.sh fedora      # or debian, ubuntu, arch, neon
```

`./packaging/install.sh --build-only` builds for the host distribution.
`./packaging/install.sh --system` builds and tests first, then asks the
distribution package manager to install through PolicyKit.

After qualifying the native x86-64 packages, standalone bundles and Fedora ARM64 preview
package, assemble and sign the release set with:

```sh
./packaging/release-artifacts.sh ./release \
  build-out/fedora-x86_64 build-out/fedora-aarch64 \
  build-out/debian build-out/ubuntu build-out/arch build-out/neon \
  build-out/portable
```

Sign both Fedora RPMs before assembling the release. The script requires the
native and standalone packages, application and dependency source archives, and
published release key. It creates `SHA256SUMS` and `SHA256SUMS.asc`. It uses GPG key
`60C38F37374C2B51BE7CA8CC698CE0575AED79AA` by default; set
`DWARFSCTL_SIGNING_KEY` to select another secret key explicitly. It never uses
the SSH keys configured for Git remotes.

See [CONTRIBUTING.md](../CONTRIBUTING.md) for supported targets, the native
development build and release validation boundaries.

## Arch Linux

Build with `./packaging/container-build.sh arch`, then run
`./packaging/test-package.sh arch`. The native `.pkg.tar.zst` is written to
`build-out/arch/`; install a qualified package with `sudo pacman -U PACKAGE`.
The PKGBUILD packages the payload tested in the Arch container, including the
standalone app and desktop integration. It is not an AUR submission recipe.
Arch is a rolling target; rebuild against current repositories before release.
The missing parallel-hashmap headers come from a checksummed upstream 2.0.0
archive; their source and license are included in the package.
The complete release set requires the qualified Arch package and its extra
source archive alongside both Fedora architectures, Debian and Ubuntu.

## Standalone Utility packages

The x86-64 Flatpak and AppImage run DwarFS Utility on Wayland. Utility can
create images, browse and search without mounting, check integrity, and extract
all or selected files. Use a native package for mounting, Dolphin menus,
Properties, thumbnails, and the Plasma tray. The standalone packages have their
own recent-image history. Checksum manifest export and verification are
available in the native package and AppImage.

In the Debian 13 desktop build environment, run
`packaging/build-all.sh BUILD_DIR STAGE`. The parent directory must exist,
and `STAGE` must be a new path. Install `qt6-wayland`,
`qt6-xdgdesktopportal-platformtheme`, and `qt6-svg-plugins` in that environment.
Then make an AppDir there and package it on a host with Flatpak, the
`org.kde.Sdk//6.11` SDK and the `org.kde.Platform//6.11` runtime installed.

```sh
bash packaging/portable/appdir.sh STAGE NEW_APPDIR TOOLS_DIR
bash packaging/portable/package.sh NEW_APPDIR TOOLS_DIR NEW_OUTPUT_DIR
```

Use the x86-64 [linuxdeploy 1-alpha-20251107-1](https://github.com/linuxdeploy/linuxdeploy/releases/tag/1-alpha-20251107-1),
[linuxdeploy Qt plugin](https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/tag/continuous),
[appimagetool 1.9.1](https://github.com/AppImage/appimagetool/releases/tag/1.9.1),
and [type 2 runtime 20251108](https://github.com/AppImage/type2-runtime/releases/tag/20251108)
binaries in `TOOLS_DIR`. Both scripts check the pinned SHA-256 hashes in
`packaging/portable/tool-checksums.sha256` before running the tools.
The AppImage needs a compatible host system with FUSE support for direct
launch. To add the AppImage launcher and its task icon to Plasma, run the
AppImage with `--install-desktop` from the location you plan to keep it. Run
it with `--remove-desktop` to remove that launcher and icon. The Flatpak
installer registers its own launcher and task icon. The Flatpak uses the desktop file chooser portal for image and
folder access. Select an output folder when creating or extracting an image.
The bundle can be installed from a local file with no Flatpak app repository.

Before distributing the standalone bundles, qualify both on a clean desktop and
publish `dwarfsctl-VERSION-portable-dependencies.tar.xz` alongside them. This
archive contains the exact Debian source packages, their distribution patches,
and the AppImage runtime source and build instructions. The application source
archive supplies the portable build recipes. The AppDir records bundled Debian
package and source versions in `usr/share/licenses/dwarfsctl/portable-debian-sources.tsv`.
Include both bundles and all corresponding sources in the signed release manifest.

The AppImage uses KDE's portal folder picker. Host URL launchers receive the original host library and configuration environment, keeping bundled Qt libraries out of Dolphin and the web browser. The standalone Flatpak uses its desktop portals.

## KDE neon

The `neon` target builds against KDE neon User Edition on its
Ubuntu 24.04 base, using the official `plasma:user` container. This is a separate
target from Ubuntu 26.04. Build and check a package with:

```sh
bash packaging/container-build.sh neon
bash packaging/test-package.sh neon
```

The output is `build-out/neon/dwarfs-dolphin_VERSION-1_neon24.04_amd64.deb`.
It contains the native Dolphin plugins, tray, Utility and pinned DwarFS engine.
When fmt from the base system is too old, the build links a checksummed fmt
12.1.0 statically and includes its corresponding source and license.
Container installation checks and desktop acceptance are separate gates.
Qualify on a clean neon User Edition Plasma session before each release. Testing and Unstable editions require their own qualification.

## KDE Linux companion preview

KDE Linux uses immutable OS images rather than Debian packages. The companion
contains the native app and Dolphin integration built for one exact OS image
and architecture; a `.deb`, Flatpak or AppImage cannot install those host plugins.
Flatpak and AppImage still provide the standalone Utility.

The product installer lives in `packaging/kde-linux/`. Release archives include
its [installation and verification instructions](kde-linux/INSTALL.txt).
The user-facing guide is at <https://dwfs.entropy.quest/kde-linux/>.

A release archive bundles the native app and integration for the qualified OS
images; it is not an add-on that requires the standalone Flatpak.

It requires a separately
signed, qualified payload and catalog for the target OS image. Source availability
alone does not establish compatibility with an arbitrary KDE Linux image. The
initial preview profile is testing x86-64 with the observed single-layer versioned
configuration layout. Other images and layouts need qualification.

Authenticate a delivered installer archive and its checksum manifest against the
independently trusted existing release key **before** extracting or executing it.
After extraction, check its signed controller inventory. A key included in a
download does not authenticate itself. Fresh installation uses the verified
`install.sh bootstrap`; migration accepts only named signed predecessors and an
unchanged release certificate.

Companion downloads run as the normal user over HTTPS. Administrator approval is
required to stage them; the root installer verifies a private snapshot, signatures,
exact target and replay counters. Staging does not change running libraries.
Activation happens at boot. Missing or damaged integration pauses without blocking
the OS; removal stays disabled until an explicit reinstall.

For a qualified future OS, the downloader's `--image VERSION --with-fallback`
prepares both target and running-image fallback. `install.sh coordinate-os CACHE
--image VERSION` verifies both, delegates OS acquisition to the installed normally
verifying `systemd-sysupdate`, checks startup configuration and selects the target
for the next boot. It does not reboot. `install.sh os-rollback` validates and
selects the recorded fallback for one boot; it preserves replay history and the
OS's persistent default boot policy.

The native completion hook and bounded timer report readiness only: no download,
reboot or boot selection. Ordinary Discover OS updates remain independent.
An OS update without a matching qualified companion may temporarily pause
native integration. The delivery guide accompanying a qualified build gives its
exact compatibility, authenticated origin and catalog-expiry instructions.

The assembly recipes are included alongside the installer. Run them against a
native staging tree built on the exact target image, using a new output directory:

```sh
python3 packaging/kde-linux/stage.py --payload /absolute/native-stage \
  --os-release /usr/lib/os-release --qt-plugins /usr/lib/qt6/plugins \
  --output /absolute/new/extension
python3 packaging/kde-linux/bundle.py --payload /absolute/new/extension \
  --version "$(cat VERSION)" --revision BUILD_REVISION \
  --output /absolute/new/bundle
```

Assembly does not grant compatibility or publish a build. Qualification and
release-key signing are separate gates; the installer accepts only authenticated
inputs. Staging records are excluded from the installed bundle, and the signed
manifest records the explicit application version.
