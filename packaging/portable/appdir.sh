#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
stage=$(realpath -e "${1:?usage: appdir.sh STAGE NEW_APPDIR LINUXDEPLOY_DIR}")
appdir=$(realpath -m "${2:?missing AppDir}")
tools=$(realpath -e "${3:?missing tools directory}")
(cd "$tools" && sha256sum --check --strict "$repo/packaging/portable/tool-checksums.sha256")
test ! -e "$appdir"
id=org.quest.entropy.dwarfsctl.Utility
portable="$repo/packaging/portable"
mkdir -p "$appdir"
for executable in bin/dwarfsctl bin/dwarfsctl-manager libexec/dwarfsctl-engine; do
    install -Dm755 "$stage/usr/$executable" "$appdir/usr/$executable"
done
install -Dm755 "$portable/dwarfsctl-utility" "$appdir/usr/bin/dwarfsctl-utility"
install -Dm644 "$portable/$id.desktop" "$appdir/usr/share/applications/$id.desktop"
install -Dm644 "$portable/$id.metainfo.xml" "$appdir/usr/share/metainfo/$id.metainfo.xml"
install -Dm644 "$repo/kde/tray/resources/dwarfsctl-app.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/$id.svg"
install -Dm644 "$repo/kde/mime/packages/application-x-dwarfs.xml" "$appdir/usr/share/mime/packages/$id.xml"
install -Dm644 "$repo/kde/mime/icons/dwarfsctlimage.svg" "$appdir/usr/share/icons/hicolor/scalable/mimetypes/dwarfsctlimage.svg"
ln -s "$id.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/dwarfsctl.svg"
cp -a "$stage/usr/share/dwarfsctl" "$appdir/usr/share/"
install -Dm644 "$repo/LICENSE" "$appdir/usr/share/licenses/dwarfsctl/LICENSE"
install -Dm644 "$repo/THIRD_PARTY_NOTICES.md" "$appdir/usr/share/licenses/dwarfsctl/THIRD_PARTY_NOTICES.md"
if [[ -d "$stage/usr/share/licenses/dwarfsctl/dwarfs" ]]; then
    cp -a "$stage/usr/share/licenses/dwarfsctl/dwarfs" "$appdir/usr/share/licenses/dwarfsctl/"
fi

export APPIMAGE_EXTRACT_AND_RUN=1 QMAKE=${QMAKE:-qmake6}
export PATH="$tools:$PATH"
qt_plugins=$("$QMAKE" -query QT_INSTALL_PLUGINS)
required_plugins=(
    platforms/libqwayland-generic.so
    wayland-shell-integration/libxdg-shell.so
    platformthemes/libqxdgdesktopportal.so
    iconengines/libqsvgicon.so
    imageformats/libqsvg.so
    imageformats/libqjpeg.so
)
plugin_dependencies=()
for plugin in "${required_plugins[@]}"; do
    test -f "$qt_plugins/$plugin" || { echo "Missing Qt plugin: $plugin" >&2; exit 1; }
    plugin_dependencies+=(--library "$qt_plugins/$plugin")
done
"$tools/linuxdeploy-x86_64.AppImage" --appdir "$appdir" \
    --desktop-file "$appdir/usr/share/applications/$id.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/scalable/apps/$id.svg" \
    --executable "$appdir/usr/bin/dwarfsctl-manager" \
    --executable "$appdir/usr/bin/dwarfsctl" \
    --executable "$appdir/usr/libexec/dwarfsctl-engine" \
    "${plugin_dependencies[@]}" --plugin qt
for plugin in "${required_plugins[@]}"; do
    mkdir -p "$appdir/usr/plugins/$(dirname -- "$plugin")"
    mv -f "$appdir/usr/lib/${plugin##*/}" "$appdir/usr/plugins/$plugin"
done
# linuxdeploy also places explicitly supplied executables under usr/bin.
rm -f "$appdir/usr/bin/dwarfsctl-engine"
install -Dm755 "$portable/AppRun" "$appdir/AppRun"
# Use the Wayland platform plugin in the standalone packages.
find "$appdir/usr" -type f -name libqxcb.so -delete
license_dir="$appdir/usr/share/licenses/dwarfsctl"
for package in "$appdir/usr/share/doc/"*; do
    dpkg-query -W -f='${binary:Package}\t${Version}\t${source:Package}\t${source:Version}\n' "${package##*/}"
done | sort -u > "$license_dir/portable-debian-sources.tsv"
