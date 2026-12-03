#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
# Run as root in a disposable KDE neon build container.
set -euo pipefail
. /etc/os-release
if [[ "$ID" != neon || $EUID -ne 0 ]]; then
    printf 'Run this dependency setup as root in a KDE neon container.\n' >&2
    exit 2
fi
export DEBIAN_FRONTEND=noninteractive
apt-get update
boost_process=()
if apt-cache show libboost-process-dev 2>/dev/null | grep '^Package:' >/dev/null; then
    boost_process+=(libboost-process-dev)
fi
apt-get install -y --no-install-recommends \
    ca-certificates curl xz-utils patch cmake ninja-build g++-14 pkg-config python3 gettext appstream dbus-daemon dpkg-dev fakeroot \
    libboost-chrono-dev libboost-container-dev libboost-context-dev libboost-filesystem-dev libboost-program-options-dev \
    "${boost_process[@]}" nlohmann-json3-dev libssl-dev libarchive-dev libxxhash-dev libzstd-dev liblz4-dev liblzma-dev \
    libbrotli-dev libflac++-dev libfmt-dev librange-v3-dev libparallel-hashmap-dev libutfcpp-dev libfuse3-dev \
    libtomlplusplus-dev qt6-base-dev qt6-svg-dev extra-cmake-modules libkf6coreaddons-dev libkf6i18n-dev \
    libkf6kio-dev libkf6jobwidgets-dev libkf6notifications-dev libkf6statusnotifieritem-dev \
    libkf6iconthemes-dev libkf6widgetsaddons-dev

# The noble base has fmt 9. DwarFS 0.15.10 needs fmt 10 or newer with GCC.
if ! pkg-config --atleast-version=10.0 fmt; then
    fmt_version=12.1.0
    fmt_sha=ea7de4299689e12b6dddd392f9896f08fb0777ac7168897a244a6d6085043fea
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    archive="$work/fmt-$fmt_version.tar.gz"
    curl --fail --location --retry 3 -o "$archive" \
        "https://codeload.github.com/fmtlib/fmt/tar.gz/refs/tags/$fmt_version"
    printf '%s  %s\n' "$fmt_sha" "$archive" | sha256sum --check -
    tar -xzf "$archive" -C "$work"
    CC=gcc-14 CXX=g++-14 cmake -S "$work/fmt-$fmt_version" -B "$work/build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local \
        -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DFMT_DOC=OFF -DFMT_TEST=OFF
    cmake --build "$work/build" --parallel "${JOBS:-2}"
    cmake --install "$work/build"
    install -Dm644 "$archive" "/usr/local/share/dwarfsctl-neon/sources/fmt-$fmt_version.tar.gz"
    install -Dm644 "$work/fmt-$fmt_version/LICENSE" /usr/local/share/dwarfsctl-neon/licenses/fmt/LICENSE
fi
