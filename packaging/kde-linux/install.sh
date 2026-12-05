#!/bin/sh
# Verify the detached archive signature before extraction/execution. See VERIFY.txt.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case "${1:-}" in
    bootstrap|check|migrate) exec /usr/bin/python3 -I "$here/trust.py" "$@" ;;
    install|update|prestage|coordinate-os)
        [ "$#" -ge 2 ] || { echo 'A bundle/download directory is required.' >&2; exit 2; }
        bundle=$(/usr/bin/realpath -e -- "$2")
        operation=$1
        shift 2
        set -- "$operation" "$bundle" "$@"
        ;;
esac
manager=/var/lib/dwarfsctl-companion/control/manager.py
test -f "$manager" || { echo 'Verify and bootstrap the signed installer first.' >&2; exit 2; }
case "${1:-}" in
    status|-h|--help) exec /usr/bin/python3 -I "$manager" "$@" ;;
esac
if [ "$(id -u)" -eq 0 ]; then
    exec /usr/bin/python3 -I "$manager" "$@"
fi
exec /usr/bin/run0 --chdir=/ /usr/bin/python3 -I "$manager" "$@"
