#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-esp32s2_lolin_mini}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD}"
ESP_DEVICE="${ESP_DEVICE:-/dev/ttyACM0}"

west flash -d "$BUILD_DIR" --esp-device "$ESP_DEVICE"
