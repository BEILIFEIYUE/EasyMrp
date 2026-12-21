#!/bin/sh
# Common EasyMrp entry point: run, build, test, package.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -n "${PYTHON:-}" ]; then
    py=$PYTHON
elif command -v python3 >/dev/null 2>&1 && python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)' >/dev/null 2>&1; then
    py=python3
elif command -v python >/dev/null 2>&1 && python -c 'import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)' >/dev/null 2>&1; then
    py=python
elif command -v py >/dev/null 2>&1; then
    py="py -3"
else
    echo "Python 3.11 or newer is required; set PYTHON to the interpreter." >&2
    exit 1
fi
# shellcheck disable=SC2086
exec $py "$root/scripts/dev.py" "$@"
