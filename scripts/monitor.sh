#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-doit_esp32_devkit_v1/esp32/procpu}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
ESP_DEVICE="${ESP_DEVICE:-/dev/ttyUSB0}"

if [[ ! -d "$BUILD_DIR" ]]; then
  echo "Build directory not found: $BUILD_DIR" >&2
  exit 1
fi

cd "$BUILD_DIR"
west espressif monitor -p "$ESP_DEVICE"
