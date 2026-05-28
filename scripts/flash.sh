#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-doit_esp32_devkit_v1/esp32/procpu}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
ESP_DEVICE="${ESP_DEVICE:-/dev/ttyUSB0}"

west flash -d "$BUILD_DIR" --esp-device "$ESP_DEVICE"
