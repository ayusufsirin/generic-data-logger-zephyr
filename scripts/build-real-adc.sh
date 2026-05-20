#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-esp32s2_lolin_mini}"
BUILD_DIR="${BUILD_DIR:-build/${BOARD}-real-adc}"
OVERLAY="${OVERLAY:-app/overlays/esp32s2_lolin_mini_real_adc.overlay.example}"

west build -b "$BOARD" app -d "$BUILD_DIR" -p always -- \
  -DEXTRA_CONF_FILE=app/configs/real_adc.conf \
  -DDTC_OVERLAY_FILE="$OVERLAY"
