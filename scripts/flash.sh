#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROM_LIBC_TOOL="${GDL_ROM_LIBC_TOOL:-$SCRIPT_DIR/check-rom-libc.py}"

BOARD="${BOARD:-esp32s2_lolin_mini}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
ESP_DEVICE="${ESP_DEVICE:-/dev/ttyACM0}"

ELF="$BUILD_DIR/zephyr/zephyr.elf"
BIN="$BUILD_DIR/zephyr/zephyr.bin"
CFG="$BUILD_DIR/zephyr/.config"

for required in "$ELF" "$BIN" "$CFG"; do
  [[ -f "$required" ]] || { echo "FAIL: missing built artifact $required (build first)" >&2; exit 1; }
done

# Fail closed: revalidate linked ESP32-S2 ELF immediately before flashing and prevent rebuilds.
if [[ "${BOARD,,}" == esp32s2* ]] || grep -q '^CONFIG_SOC_SERIES_ESP32S2=y$' "$CFG"; then
  python3 "$ROM_LIBC_TOOL" "$BUILD_DIR"
fi

echo "=== Flash Artifact Identity ==="
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  echo "App HEAD: $(git rev-parse HEAD)"
fi
sha256sum "$ELF" "$BIN"

west flash -d "$BUILD_DIR" --no-rebuild --esp-device "$ESP_DEVICE"
