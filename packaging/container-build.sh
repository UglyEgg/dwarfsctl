#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
. packaging/targets.sh
. packaging/source-date-epoch.sh
distro=${1:-fedora}
reference_check=${2:-}
if (( $# > 2 )) || [[ -n "$reference_check" && "$reference_check" != --check-reference ]]; then
  echo "Usage: $0 [fedora|debian|ubuntu|arch|neon] [--check-reference]" >&2
  exit 2
fi
case "$distro" in
 fedora) recipe=fedora; base=registry.fedoraproject.org/fedora:$FEDORA_RELEASE ;;
 debian) recipe=debian; base=debian:trixie-slim ;;
 ubuntu) recipe=debian; base=ubuntu:26.04 ;;
 arch|neon) ;;
 *) echo 'Expected fedora, debian, ubuntu, arch or neon' >&2; exit 2 ;;
esac
checkout=$PWD
sandbox=$(mktemp -d)
trap 'rm -rf -- "$sandbox"' EXIT
# Label only a disposable copy of the corresponding source.
bash packaging/source-release.sh "$sandbox"
version=$(<VERSION)
tar -xzf "$sandbox/dwarfs-dolphin-$version-source.tar.gz" -C "$sandbox"
cd -- "$sandbox/dwarfs-dolphin-$version"

build_arch=()
build_env=()
if [[ "$distro" == fedora ]]; then build_arch=(--arch "$FEDORA_ARCH"); fi
if [[ "$distro" == neon ]]; then build_env=(--env CC=gcc-14 --env CXX=g++-14); fi
image="localhost/dwarfsctl-desktop-$distro"
case "$distro" in
  arch|neon)
    podman build -t "$image" -f "packaging/containers/reader/Containerfile.$distro" .
    ;;
  *)
    reader_image="localhost/dwarfsctl-reader-$distro"
    podman build "${build_arch[@]}" --build-arg "BASE=$base" -t "$reader_image" -f "packaging/containers/reader/Containerfile.$recipe" .
    podman build "${build_arch[@]}" --build-arg "BASE=$reader_image" -t "$image" -f "packaging/containers/reader/Containerfile.desktop-$recipe" .
    ;;
esac
podman run "${build_arch[@]}" "${build_env[@]}" --rm --env "SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH" \
  -v "$PWD:/work:Z" "$image" bash -ec '
    distro=$1
    reference_check=$2
    stage_root=$(mktemp -d)
    stage=$stage_root/payload
    out=build-out/$distro
    bash packaging/build-all.sh "build/$distro" "$stage"
    if [[ "$reference_check" == --check-reference ]]; then
      # Use this payload while its stage is still available.
      bash tests/reader/run.sh "$stage/usr/bin/dwarfsctl" "$stage/usr/libexec/dwarfsctl-engine" "$stage_root/reference"
    fi
    if [[ "$distro" == arch ]]; then
      install -Dm644 /tmp/phmap.tar.gz "$stage/usr/share/dwarfsctl/sources/parallel-hashmap-2.0.0.tar.gz"
      # makepkg drops to nobody. Let it traverse only the staging parent.
      chmod 0711 -- "$stage_root"
      bash packaging/arch/package.sh "$stage" "$out"
      bash packaging/source-release.sh "$out"
    else
      bash packaging/package.sh "$stage" "$out"
    fi
  ' bash "$distro" "$reference_check"


mkdir -p -- "$checkout/build-out/$distro"
cp -R --preserve=mode,timestamps -- "build-out/$distro/." "$checkout/build-out/$distro/"
