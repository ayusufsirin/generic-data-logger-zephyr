#!/usr/bin/env bash
set -euo pipefail

BOARD="${BOARD:-esp32s2_lolin_mini}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
ENABLE_WIFI="${ENABLE_WIFI:-1}"

if [[ -z "${EXTRA_CONF_FILE:-}" ]]; then
  case "$BOARD" in
    esp32s2_lolin_mini)
      EXTRA_CONF_FILE="configs/real_adc.conf;configs/acs758_100b_3v3_direct.conf;configs/sd_csv.conf;configs/uart_status.conf;configs/ota.conf"
      if [[ "$ENABLE_WIFI" == "1" ]]; then
        EXTRA_CONF_FILE="configs/real_adc.conf;configs/acs758_100b_3v3_direct.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf;configs/uart_status.conf;configs/ota.conf"
      fi
      ;;
    *)
      EXTRA_CONF_FILE="configs/real_adc.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf;configs/ota.conf"
      ;;
  esac
fi

EXTRA_DTC_OVERLAY_FILE="${EXTRA_DTC_OVERLAY_FILE:-overlays/${BOARD_SLUG}_real_adc.overlay.example}"

west build -s app -b "$BOARD" -d "$BUILD_DIR" -p always -- \
  -DEXTRA_CONF_FILE="$EXTRA_CONF_FILE" \
  -DEXTRA_DTC_OVERLAY_FILE="$EXTRA_DTC_OVERLAY_FILE"
