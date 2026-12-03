#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd -- "$(dirname -- "$0")"
: "${podir:?set podir to the absolute output directory}"
: "${XGETTEXT:=xgettext}"

# Utility and the tray share a domain and compile code from the Dolphin plugin.
mapfile -d '' sources < <(
    find kde/manager/src kde/tray/src kde/common kde/kf6-plugin/src \
        -type f \( -name '*.cpp' -o -name '*.h' \) -print0 | LC_ALL=C sort -z
)
# KDE's extraction runner may include options in XGETTEXT.
options=()
if $XGETTEXT --help | grep -F -- ' --no-git' >/dev/null; then
    options+=(--no-git)
fi
# shellcheck disable=SC2086
$XGETTEXT "${options[@]}" --from-code=UTF-8 --language=C++ \
    --keyword=i18n --keyword=i18nc:1c,2 --keyword=i18np:1,2 --keyword=i18ncp:1c,2,3 \
    --keyword=I18N_NOOP --keyword=I18N_NOOP2:1c,2 \
    --flag=i18n:1:kde-format --flag=i18nc:2:kde-format \
    --flag=i18np:1:kde-format --flag=i18np:2:kde-format \
    --flag=i18ncp:2:kde-format --flag=i18ncp:3:kde-format \
    --package-name=DwarFSctl --output="$podir/dwarfsctl.pot" "${sources[@]}"
