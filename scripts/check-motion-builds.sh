#!/usr/bin/env bash
# Run in the existing Zephyr workspace/container; no flashing.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
command -v west >/dev/null || { echo 'west is required; enter ./docker-shell.sh' >&2; exit 1; }
out="${VALIDATION_DIR:-build/motion-validation}"
mkdir -p "$out"
{ git rev-parse HEAD; west --version; git -C zephyr rev-parse HEAD; } > "$out/environment.txt"
west manifest --freeze > "$out/west-manifest.yml"
run() {
    local name="$1"; shift
    printf '\n=== %s ===\n' "$name"
    env -u EXTRA_CONF_FILE -u EXTRA_DTC_OVERLAY_FILE -u GDL_EXTRA_CONF_FILE -u MOTION_SENSORS \
        BOARD=esp32s2_lolin_mini BUILD_DIR="$out/$name" "$@" ./scripts/build.sh \
        2>&1 | tee "$out/$name.log"
    # Record effective configuration and DT independently of build directory tree.
    cp "$out/$name/zephyr/.config" "$out/$name.config"
    cp "$out/$name/zephyr/zephyr.dts" "$out/$name.dts"
}
# Integrated candidate first; if it fails, the log is the first debugging input.
run motion-full PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1
if [[ "${INTEGRATED_ONLY:-0}" == 1 ]]; then exit 0; fi
run motion-sd PROFILE=motion_logger ENABLE_WIFI=0 ENABLE_SD=1 ENABLE_MQTT=0 ENABLE_WEB=0
for sensor in mpu6050 lsm303dlhc adxl345; do
    run "$sensor" PROFILE=motion_logger MOTION_SENSORS="$sensor" ENABLE_WIFI=0 ENABLE_SD=1 ENABLE_MQTT=0 ENABLE_WEB=0
done
run motion-mqtt PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=0 ENABLE_MQTT=1 ENABLE_WEB=0
run motion-web PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=0 ENABLE_MQTT=0 ENABLE_WEB=1
run combined PROFILE=combined_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1
run combined-sd PROFILE=combined_logger ENABLE_WIFI=0 ENABLE_SD=1 ENABLE_MQTT=0 ENABLE_WEB=0
run motion-ap PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=0 ENABLE_WEB=0
VALIDATION_DIR="$out/baseline" ./scripts/check-baseline-builds.sh
printf '\nPASS: target build matrix\n'
