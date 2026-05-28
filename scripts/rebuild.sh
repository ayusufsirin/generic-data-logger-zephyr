#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-doit_esp32_devkit_v1/esp32/procpu}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"

west build -b "$BOARD" app -d "$BUILD_DIR" -p always
