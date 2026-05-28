#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-doit_esp32_devkit_v1/esp32/procpu}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
EXTRA_CONF_FILE="${EXTRA_CONF_FILE:-configs/real_adc.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf}"
EXTRA_DTC_OVERLAY_FILE="${EXTRA_DTC_OVERLAY_FILE:-overlays/${BOARD_SLUG}_real_adc.overlay.example}"

west build -s app -b "$BOARD" -d "$BUILD_DIR" -p always -- \
  -DEXTRA_CONF_FILE="$EXTRA_CONF_FILE" \
  -DEXTRA_DTC_OVERLAY_FILE="$EXTRA_DTC_OVERLAY_FILE"
