#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MPY_DIR="${MPY_DIR:-$ROOT/.deps/micropython}"

"$ROOT/scripts/bootstrap.sh"

if ! command -v idf.py >/dev/null 2>&1; then
    echo "error: idf.py not found; activate ESP-IDF 5.5.6 first" >&2
    exit 1
fi

JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"

make -C "$MPY_DIR/ports/esp32" BOARD=ESP32_S3_DAP -j"$JOBS"

echo
echo "Firmware:"
echo "  $MPY_DIR/ports/esp32/build-ESP32_S3_DAP/firmware.bin"
echo "  $MPY_DIR/ports/esp32/build-ESP32_S3_DAP/micropython.bin"
