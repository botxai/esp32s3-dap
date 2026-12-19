#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MPY_BASE="$(tr -d '[:space:]' < "$ROOT/micropython-base.txt")"
MPY_DIR="${MPY_DIR:-$ROOT/.deps/micropython}"
MPY_URL="${MPY_URL:-https://github.com/micropython/micropython.git}"

echo "[bootstrap] MicroPython base: $MPY_BASE"
echo "[bootstrap] checkout: $MPY_DIR"

if [ ! -d "$MPY_DIR/.git" ]; then
    mkdir -p "$(dirname "$MPY_DIR")"
    git clone "$MPY_URL" "$MPY_DIR"
fi

if ! git -C "$MPY_DIR" cat-file -e "${MPY_BASE}^{commit}" 2>/dev/null; then
    git -C "$MPY_DIR" fetch origin
fi

git -C "$MPY_DIR" checkout -f "$MPY_BASE"
git -C "$MPY_DIR" submodule update --init --recursive

cp -a "$ROOT/ports/." "$MPY_DIR/ports/"
cp -a "$ROOT/shared/." "$MPY_DIR/shared/"
cp -a "$ROOT/wifi_dap.py" "$MPY_DIR/wifi_dap.py"

echo "[bootstrap] overlay applied"
