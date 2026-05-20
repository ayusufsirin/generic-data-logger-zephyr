#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-esp32s2_lolin_mini}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD}"

west build -b "$BOARD" app -d "$BUILD_DIR" -p always
