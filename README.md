<p align="center">
  <img src="kde/tray/resources/dwarfsctl-app.svg" width="128" alt="DwarFSctl application icon">
</p>

<h1 align="center">DwarFSctl (legacy)</h1>

> **DwarFSctl 1.5.0 is the final release.** Development continues in [Kairna](https://github.com/UglyEgg/kairna), which supports DwarFS, SquashFS and self-contained EROFS. Existing DwarFS images need no conversion.
>
> [Download Kairna](https://kairna.entropy.quest/download/) · [Migration guide](https://kairna.entropy.quest/guide/#migrate)
>
> Remove the old native package before installing Kairna. The two packages share Dolphin plugin paths. The instructions below are for existing DwarFSctl installations.

<p align="center">DwarFS images, integrated with KDE Plasma and Dolphin.</p>

<p align="center">
  <a href="https://github.com/UglyEgg/dwarfsctl/actions/workflows/ci.yml"><img src="https://github.com/UglyEgg/dwarfsctl/actions/workflows/ci.yml/badge.svg" alt="CI status"></a>
  <a href="https://www.opendesktop.org/p/2381869"><img src="docs/badges/opendesktop.svg" alt="Download on OpenDesktop"></a>
</p>

Open a compressed DwarFS image in **DwarFS Utility** to browse its files,
preview a photo or text file, or extract a folder. You can do all three
without mounting the image. To see what changed between two backups,
compare the images and filter the list of changes.

With the native package, open an image in Dolphin as a read-only volume.
It appears in **Places** until you eject it. Right-click an image for
extraction and **Properties**, or use the Plasma tray to manage mounts
and settings.

The application ships the DwarFS engine it was tested with, so installation
does not require separate DwarFS command-line tools.

Visit [dwfs.entropy.quest](https://dwfs.entropy.quest/) for the project overview,
everyday guide and downloads.

> DwarFSctl is an independent project. It is not affiliated with or endorsed by
> KDE or the DwarFS project.

## DwarFS Utility

Open **DwarFS Utility** from the application launcher and choose **Open Image**.
The overview shows how much space the image saves. Choose **Verify** to check
its integrity. Utility records the result and time so you can see when the
image was last checked. A previous result describes the image at that time.

![DwarFS Utility showing image size, compression savings and image details](docs/screenshots/utility-overview.png)

### Find and extract files

Use **Files** to browse folders without mounting the image. Select files or
folders, then choose **Extract Selected…**. Choose **Extract All…** for the whole
image. Both actions create a new folder inside your chosen destination and keep
the original folder paths. Existing folders are never overwritten.

![Selecting a file in Utility before extraction](docs/screenshots/utility-files.png)

Switch to **Size Map** to see which folders account for most of the original
data. Point to a ring to see the folder path and size.

![Folder sizes in a sample project](docs/screenshots/utility-contents.png)

In **Files**, select a photo or text file and press **Space** to preview it.
Use the arrow keys to browse similar files and **Esc** to close the preview.
Utility reads JPEG and PNG photos, plus BMP, GIF and WebP when their Qt
decoders are installed. Animated images show a single frame. Text previews
display UTF-8 files such as notes, logs and configuration files up to 256 KiB.

Press **Ctrl+F** to search filenames throughout the image. Filter by files
or folders and use **Next** and **Previous** to browse results in pages
of up to 500 matches. Select a result to reveal it in its folder or extract it.

### Compare two images

Choose **Image → Compare With…** in Utility, or select two local images in
Dolphin and choose **Compare DwarFS Images…**. Added and removed items are
relative to the first image. The first pass compares file information.
Choose **Verify Contents** to detect edits that leave file sizes and dates
unchanged. Filter by change, then choose which image to preview or extract
from. Selecting a folder extracts its entire contents.

![Comparison showing added, removed and changed files before content verification](docs/screenshots/utility-compare.png)

### Create an image

When creating an image, choose **Test compression** to see how much a
small sample shrinks. The test reads up to 8 MiB and leaves your settings
alone. Repeated files can save more space than the sample suggests. For the
actual size, choose **More options → Measure image size before creating**,
then **Preview**. This builds a temporary image and can take as long as creation.

### Work in Dolphin and Plasma

During native creation or extraction, choose **Run in Background** to
minimize the progress window. Follow the job in Plasma or use the tray
to return to it or cancel it.

With the native KDE integration, drag files or folders from **Files** to
Dolphin to copy them. Enable **Remember the last extraction folder** in
**Settings → General** to reuse your destination in Dolphin and Utility.
If the saved folder is unavailable or slow to respond, the picker starts beside the image.
Turn it off to forget the folder. Drop a single folder onto Utility to
start creating an image, or drop a DwarFS image to open it.

## Install

Downloads are covered by a GPG-signed checksum manifest. The Fedora RPMs also
carry package signatures.

Release packages target Fedora 45, Debian 13, Ubuntu 26.04, and Arch Linux on
x86-64, plus KDE neon User Edition on its Ubuntu 24.04 base. ARM64 builds, when available, are previews pending native Plasma testing.
Download the package for your distribution from the
[latest release](https://github.com/UglyEgg/dwarfsctl/releases/latest), then
install it with the distribution package manager:

```sh
# Fedora
sudo dnf install ./dwarfs-dolphin-*.rpm

# Debian, Ubuntu or KDE neon
sudo apt install ./dwarfs-dolphin_*.deb

# Arch Linux
sudo pacman -U ./dwarfs-dolphin-*.pkg.tar.zst
```

Log out and back in after the first installation so Plasma and Dolphin discover
every component. After an upgrade,
finish any running jobs, then reopen Utility and restart Dolphin and the tray
to load the new version.

KDE neon uses a single native `.deb` containing both Utility and the full Dolphin
integration. Flatpak or AppImage is optional; neither is required alongside it.

KDE Linux is a different, image-based system and cannot install that `.deb`.
Its native companion is an **exact-image preview**: use only a companion
explicitly qualified for your OS image. An unmatched OS image pauses native
integration without blocking startup. See the
[KDE Linux installation guide](https://dwfs.entropy.quest/kde-linux/).
The companion includes the native Utility as well as the Dolphin and Plasma
integration; a separate Flatpak or AppImage is optional.

### Standalone Utility

Standalone x86-64 Flatpak and AppImage downloads run DwarFS Utility on Wayland,
including on systems where native packages cannot be installed. They provide
creation, browsing, search, previews, comparison, integrity checks and extraction.
Mounting, Dolphin integration and the Plasma tray require a native package.
Checksum manifests are available in the native package and AppImage.

Download the bundle from the release page. For Flatpak, first configure
[Flathub](https://flathub.org/setup), then install the downloaded file:

```sh
flatpak install --user ./DwarFS-Utility-1.5.0-x86_64.flatpak
flatpak run org.quest.entropy.dwarfsctl.Utility
```

For AppImage, make the file executable and run it. It requires FUSE support;
if that is unavailable, use the extract-and-run option:

```sh
chmod +x ./DwarFS-Utility-1.5.0-x86_64.AppImage
./DwarFS-Utility-1.5.0-x86_64.AppImage
# Without FUSE:
./DwarFS-Utility-1.5.0-x86_64.AppImage --appimage-extract-and-run
```

To add its launcher and task icon, run the AppImage with `--install-desktop`
from the location where you plan to keep it. Use `--remove-desktop` to remove
that launcher. See the [packaging guide](packaging/README.md#standalone-utility-packages)
for build and source details.

On KDE, AppImage uses the desktop's portal file picker and its Places bookmarks.
If the portal is unavailable at startup, Qt falls back to its basic picker.

## Use it

In Dolphin:

- Right-click a folder and choose **Build image → DwarFS**.
- Open a `.dwarfs` file to mount it and show the volume in Places.
- Browse an image without mounting it through its `dwarfs:` location.
- Open **Properties → DwarFS Image** for contents, compression and mount state.
- Use the file menu to extract, check integrity or work with checksums.
- Open tray **Settings…** to choose creation and mount behavior.

Utility and the tray share recent-image history and its limit in Settings.
Utility’s Overview and Dolphin Properties show the latest integrity check.
**View History…** in Overview shows up to five completed checks and the last
interrupted attempt. A check tests for damage, not who created the image.
Forgetting an image also removes its checks. Turning history off clears these
records and keeps currently open images usable. Unavailable images stay
in the list with **Locate Image…**; **Show Image in Folder** reveals the source
file. Removing entries or clearing history never deletes images or unmounts
volumes.

Creation, extraction and checks show progress and elapsed time in their own
window. Cancel waits for cleanup before reporting cancellation; closing the
window requests cancellation and waits before closing. Mount operations show
their result but cannot be cancelled once dispatched.

The command-line interface exposes the same engine for scripts:

```sh
dwarfsctl build ./folder --output ./archive.dwarfs
dwarfsctl status ./archive.dwarfs
dwarfsctl mount ./archive.dwarfs
dwarfsctl extract ./archive.dwarfs ./restored
# Extract just one folder, keeping its archive-relative path:
dwarfsctl extract ./archive.dwarfs ./selected --path /Documents
dwarfsctl unmount ./archive.dwarfs
```

Run `man dwarfsctl` for command arguments and the compatibility policy. Use
`dwarfsctl --help` for the command list.

### Verify a release

Release downloads include `SHA256SUMS` and its armored GPG signature,
`SHA256SUMS.asc`. Import [the repository's release key](RELEASE_SIGNING_KEY.asc)
and confirm its complete fingerprint before trusting the manifest:

```sh
gpg --import RELEASE_SIGNING_KEY.asc
gpg --fingerprint 60C38F37374C2B51BE7CA8CC698CE0575AED79AA
gpg --verify SHA256SUMS.asc SHA256SUMS
sha256sum --check --ignore-missing SHA256SUMS
```

Confirm your package appears in the checksum output with `OK`.

## What is included

- `dwarfsctl`, the public CLI and configuration service
- a private engine built from pinned DwarFS 0.15.10 source
- Dolphin file actions and a Properties page
- read-only `dwarfs:` browsing through KIO
- a Plasma tray application and D-Bus mount service
- DwarFS Utility, an optional standalone workspace with exact compression and
  bounded Content Rings views for managing several images
- MIME identification, icons and thumbnails for `.dwarfs` files

Images and mounted volumes are read-only. Extract files to a normal directory
before editing them. Browsing through `dwarfs:` does not show modification times;
mount the image when those timestamps matter.

## Build and contribute

The supported build uses Podman to create and test a native package for one of
the target distributions:

```sh
./packaging/container-build.sh fedora   # or debian, ubuntu, arch
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for the architecture, development build,
tests and contribution expectations. The stable mount-service interface is
documented in [docs/DBUS_API.md](docs/DBUS_API.md).

## Security and licensing

Report vulnerabilities through GitHub's private
[security advisory form](https://github.com/UglyEgg/dwarfsctl/security/advisories/new).

DwarFSctl is licensed under GPL-3.0-or-later. Packages include the corresponding
application and pinned DwarFS source, along with third-party notices. See
[LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Use of AI

I lead the engineering work on DwarFSctl and make the design and release
decisions. I use AI coding assistants to help write and review code, develop
tests, and draft documentation. I decide what ships and take responsibility for
each release.

Copyright © 2026 Richard Majewski.
