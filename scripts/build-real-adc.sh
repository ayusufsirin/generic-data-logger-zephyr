#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-doit_esp32_devkit_v1/esp32/procpu}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/${BOARD_SLUG}-real-adc}"
OVERLAY="${OVERLAY:-overlays/${BOARD_SLUG}_real_adc.overlay.example}"

west build -b "$BOARD" app -d "$BUILD_DIR" -p always -- \
  -DEXTRA_CONF_FILE=configs/real_adc.conf \
  -DEXTRA_DTC_OVERLAY_FILE="$OVERLAY"
