#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BASE="$(tr -d '[:space:]' < "$ROOT/micropython-base.txt")"
TARGET="${1:-${MPY_DIR:-$HOME/micropython}}"

usage() {
    cat <<EOF
Usage: $(basename "$0") [MICROPYTHON_DIR]

Copy this project's overlay files into an existing MicroPython build tree.
Default MICROPYTHON_DIR is: $HOME/micropython
It can also be supplied with the MPY_DIR environment variable.

This script does not run git checkout/reset and does not update submodules.
Existing files under ports/, shared/ and wifi_dap.py in the target tree are
overwritten by the corresponding overlay files.
EOF
}

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi

if [ ! -f "$TARGET/ports/esp32/Makefile" ] || [ ! -d "$TARGET/shared/tinyusb" ]; then
    echo "error: '$TARGET' does not look like a MicroPython source tree" >&2
    echo "       pass the MicroPython tree as the first argument or set MPY_DIR" >&2
    exit 1
fi

echo "[overlay] source: $ROOT"
echo "[overlay] target: $TARGET"

if git -C "$TARGET" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    HEAD_SHA="$(git -C "$TARGET" rev-parse HEAD 2>/dev/null || true)"
    if [ -n "$HEAD_SHA" ] && ! git -C "$TARGET" merge-base --is-ancestor "$BASE" "$HEAD_SHA" 2>/dev/null; then
        echo "warning: target HEAD is $HEAD_SHA" >&2
        echo "warning: pinned base $BASE is not in the target history" >&2
        echo "warning: the overlay targets the pinned base commit; build may fail on another revision" >&2
    fi
    if [ -n "$(git -C "$TARGET" status --porcelain 2>/dev/null || true)" ]; then
        echo "[overlay] note: target has uncommitted changes; overlay files will be overwritten"
    fi
fi

cp -a "$ROOT/ports/." "$TARGET/ports/"
cp -a "$ROOT/shared/." "$TARGET/shared/"
cp -a "$ROOT/wifi_dap.py" "$TARGET/wifi_dap.py"

echo "[overlay] applied"
echo "[overlay] build with: make -C \"$TARGET/ports/esp32\" BOARD=ESP32_S3_DAP"
