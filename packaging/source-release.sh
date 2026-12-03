#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
out=${1:?usage: source-release.sh OUTPUT_DIR}
mkdir -p "$out"
out=$(realpath "$out")
version=$(cat VERSION)
. packaging/source-date-epoch.sh
translation_sources=()
if [[ -d po ]]; then
  translation_sources+=(po)
fi
# Normalize checkout permissions while preserving executable scripts.
tar -czf "$out/dwarfs-dolphin-$version-source.tar.gz" \
  --exclude='*/__pycache__' --exclude='*.pyc' --exclude='*.pyo' \
  --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner --mode='a=rX,u+w' \
  --transform "s,^,dwarfs-dolphin-$version/," \
  VERSION LICENSE LICENSES REUSE.toml Messages.sh README.md CONTRIBUTING.md SECURITY.md CHANGELOG.md \
  RELEASE_SIGNING_KEY.asc \
  THIRD_PARTY_NOTICES.md .github .gitlab-ci.yml .gitignore .editorconfig cpp resources kde \
  tests docs man packaging justfile "${translation_sources[@]}"
