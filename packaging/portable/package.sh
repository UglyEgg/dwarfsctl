#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
appdir=$(realpath -e "${1:?usage: package.sh APPDIR TOOLS_DIR NEW_OUTPUT_DIR}")
tools=$(realpath -e "${2:?missing tools directory}")
out=$(realpath -m "${3:?missing output directory}")
(cd "$tools" && sha256sum --check --strict "$repo/packaging/portable/tool-checksums.sha256")
test ! -e "$out"
mkdir -p "$out"
id=org.quest.entropy.dwarfsctl.Utility
version=$(cat "$repo/VERSION")
export ARCH=x86_64 VERSION="$version" APPIMAGE_EXTRACT_AND_RUN=1

install -Dm755 "$repo/packaging/portable/appimage-desktop" "$appdir/usr/libexec/dwarfsctl-appimage-desktop"
install -Dm755 "$repo/packaging/portable/AppRun" "$appdir/AppRun"
install -Dm755 "$repo/packaging/portable/host-open" "$appdir/usr/libexec/host-openers/kde-open"
ln -s kde-open "$appdir/usr/libexec/host-openers/xdg-open"
"$tools/appimagetool-x86_64.AppImage" --runtime-file "$tools/runtime-x86_64" \
    --mksquashfs-opt -processors --mksquashfs-opt "${JOBS:-2}" \
    --mksquashfs-opt -mem --mksquashfs-opt 256M \
    "$appdir" "$out/DwarFS-Utility-$version-x86_64.AppImage"

build="$out/flatpak-build"
flatpak build-init --arch="$ARCH" "$build" "$id" org.kde.Sdk org.kde.Platform 6.11
cp -a "$appdir/usr/." "$build/files/"
rm -f "$build/files/libexec/dwarfsctl-appimage-desktop"
rm -rf "$build/files/libexec/host-openers"
flatpak build-finish --command=dwarfsctl-utility \
    --socket=wayland --env=QT_QPA_PLATFORM=wayland \
    --env=QT_QPA_PLATFORMTHEME=xdgdesktopportal "$build"
flatpak build-export --arch="$ARCH" "$out/flatpak-repo" "$build"
flatpak build-bundle --arch="$ARCH" --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    "$out/flatpak-repo" "$out/DwarFS-Utility-$version-x86_64.flatpak" "$id"
