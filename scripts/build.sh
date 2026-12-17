#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HAL_PREP_TOOL="${GDL_HAL_PREP_TOOL:-$SCRIPT_DIR/prepare-hal-espressif.py}"
ROM_LIBC_TOOL="${GDL_ROM_LIBC_TOOL:-$SCRIPT_DIR/check-rom-libc.py}"

BOARD="${BOARD:-esp32s2_lolin_mini}"
BOARD_SLUG="${BOARD//\//_}"
BUILD_DIR="${BUILD_DIR:-build/$BOARD_SLUG}"
PROFILE="${PROFILE:-power_logger}"

prepare_target_hal() {
  python3 "$HAL_PREP_TOOL" --apply --board "$BOARD"
}

verify_target_elf() {
  case "${BOARD,,}" in
    esp32s2*)
      python3 "$ROM_LIBC_TOOL" "$BUILD_DIR"
      ;;
  esac
}

if [[ "$PROFILE" == motion_logger || "$PROFILE" == combined_logger ]]; then
  if [[ "$BOARD" != esp32s2_lolin_mini ]]; then
    echo "Motion profiles currently support esp32s2_lolin_mini only" >&2; exit 2
  fi
  # Use a separate build directory unless explicitly supplied by the caller.
  if [[ "$BUILD_DIR" == "build/$BOARD_SLUG" ]]; then
    BUILD_DIR="build/${BOARD_SLUG}-${PROFILE}"
  fi
  ENABLE_WIFI="${ENABLE_WIFI:-0}"
  ENABLE_SD="${ENABLE_SD:-1}"
  ENABLE_MQTT="${ENABLE_MQTT:-$ENABLE_WIFI}"
  ENABLE_WEB="${ENABLE_WEB:-$ENABLE_WIFI}"
  MOTION_SENSORS="${MOTION_SENSORS:-mpu6050,lsm303dlhc,adxl345}"
  for value in "$ENABLE_WIFI" "$ENABLE_SD" "$ENABLE_MQTT" "$ENABLE_WEB"; do
    [[ "$value" == 0 || "$value" == 1 ]] || { echo "ENABLE_* must be 0 or 1" >&2; exit 2; }
  done
  if [[ "$ENABLE_WIFI" == 0 && ( "$ENABLE_MQTT" == 1 || "$ENABLE_WEB" == 1 ) ]]; then
    echo "MQTT/Web require ENABLE_WIFI=1" >&2; exit 2
  fi
  if [[ -z "${EXTRA_CONF_FILE:-}" ]]; then
    conf=(); overlays=(overlays/esp32s2_motion_i2c.overlay)
    if [[ "$PROFILE" == motion_logger ]]; then
      conf+=(configs/motion_only.conf)
      overlays+=(overlays/esp32s2_no_adc.overlay)
    else
      conf+=(configs/real_adc.conf configs/acs758_100b_3v3_direct.conf)
      overlays+=(overlays/esp32s2_lolin_mini_real_adc.overlay.example)
    fi
    IFS=, read -r -a sensors <<< "$MOTION_SENSORS"
    declare -A seen=()
    for sensor in "${sensors[@]}"; do
      case "$sensor" in mpu6050|lsm303dlhc|adxl345) ;; *) echo "Unknown sensor: $sensor" >&2; exit 2;; esac
      if [[ -n "${seen[$sensor]:-}" ]]; then continue; fi
      seen[$sensor]=1
      conf+=("configs/$sensor.conf")
      overlays+=("overlays/$sensor.overlay")
    done
    if [[ ${#sensors[@]} == 0 ]]; then echo "Select at least one motion sensor" >&2; exit 2; fi
    if [[ "$ENABLE_SD" == 1 ]]; then
      conf+=(configs/sd_csv.conf configs/motion_sd.conf)
      overlays+=(overlays/sd_4mhz.overlay)
    else
      overlays+=(overlays/esp32s2_no_sd.overlay)
    fi
    if [[ "$ENABLE_WIFI" == 1 ]]; then conf+=(configs/wifi_ap.conf); fi
    if [[ "$ENABLE_MQTT" == 1 ]]; then conf+=(configs/mqtt_ap.conf configs/motion_mqtt.conf); fi
    if [[ "$ENABLE_WEB" == 1 ]]; then
      conf+=(configs/web_status.conf)
      # Use the embedded motion-aware dashboard; SD assets are disabled.
      conf+=(configs/motion_web.conf)
    fi
    EXTRA_CONF_FILE=$(IFS=';'; echo "${conf[*]}")
    EXTRA_DTC_OVERLAY_FILE="${EXTRA_DTC_OVERLAY_FILE-$(IFS=';'; echo "${overlays[*]}")}"
  else
    # Custom fragments require matching explicit overlays. Never inject ADC implicitly.
    : "${EXTRA_DTC_OVERLAY_FILE:?Set matching EXTRA_DTC_OVERLAY_FILE for custom motion fragments}"
  fi
  if [[ -n "${GDL_EXTRA_CONF_FILE:-}" ]]; then EXTRA_CONF_FILE="$EXTRA_CONF_FILE;$GDL_EXTRA_CONF_FILE"; fi
  prepare_target_hal
  west build -s app -b "$BOARD" -d "$BUILD_DIR" -p always -- \
    -DEXTRA_CONF_FILE="$EXTRA_CONF_FILE" \
    -DEXTRA_DTC_OVERLAY_FILE="$EXTRA_DTC_OVERLAY_FILE"
  verify_target_elf
  exit 0
fi
if [[ "$PROFILE" != power_logger ]]; then echo "Unknown PROFILE: $PROFILE" >&2; exit 2; fi
ENABLE_WIFI="${ENABLE_WIFI:-1}"

if [[ -z "${EXTRA_CONF_FILE:-}" ]]; then
  case "$BOARD" in
    esp32s2_lolin_mini)
      EXTRA_CONF_FILE="configs/real_adc.conf;configs/acs758_100b_3v3_direct.conf;configs/sd_csv.conf;configs/uart_status.conf;configs/ota.conf"
      if [[ "$ENABLE_WIFI" == "1" ]]; then
        EXTRA_CONF_FILE="configs/real_adc.conf;configs/acs758_100b_3v3_direct.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf;configs/uart_status.conf;configs/quiet_mqtt.conf;configs/ota.conf"
      fi
      ;;
    *)
      EXTRA_CONF_FILE="configs/real_adc.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf;configs/ota.conf"
      ;;
  esac
fi

EXTRA_DTC_OVERLAY_FILE="${EXTRA_DTC_OVERLAY_FILE:-overlays/${BOARD_SLUG}_real_adc.overlay.example}"
if [[ -n "${GDL_EXTRA_CONF_FILE:-}" ]]; then EXTRA_CONF_FILE="$EXTRA_CONF_FILE;$GDL_EXTRA_CONF_FILE"; fi

prepare_target_hal
west build -s app -b "$BOARD" -d "$BUILD_DIR" -p always -- \
  -DEXTRA_CONF_FILE="$EXTRA_CONF_FILE" \
  -DEXTRA_DTC_OVERLAY_FILE="$EXTRA_DTC_OVERLAY_FILE"
verify_target_elf
