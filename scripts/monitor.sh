#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR="${BUILD_DIR:-build/esp32s2_lolin_mini}"
ESP_DEVICE="${ESP_DEVICE:-/dev/ttyACM0}"

west espressif monitor -d "$BUILD_DIR" --esp-device "$ESP_DEVICE"
