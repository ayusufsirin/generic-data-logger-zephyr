#!/usr/bin/env bash
# Actual target build gate. Run inside the pinned Zephyr workspace. No flash.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
command -v west >/dev/null || { echo 'west required; enter ./docker-shell.sh' >&2; exit 1; }
out="${VALIDATION_DIR:-build/reliability-validation}"
mkdir -p "$out"
python3 scripts/prepare-hal-espressif.py --apply --board esp32s2_lolin_mini
{ git rev-parse HEAD; west --version; git -C zephyr rev-parse HEAD; git -C zephyr describe --tags --always; } > "$out/environment.txt"
python3 scripts/capture-west-provenance.py "$out"
: > "$out/memory-summary.txt"
run() {
    local name="$1"; shift
    printf '\n=== %s ===\n' "$name"
    env -u EXTRA_CONF_FILE -u EXTRA_DTC_OVERLAY_FILE -u GDL_EXTRA_CONF_FILE -u MOTION_SENSORS \
        BOARD=esp32s2_lolin_mini BUILD_DIR="$out/$name" "$@" ./scripts/build.sh 2>&1 | tee "$out/$name.log"
    cp "$out/$name/zephyr/.config" "$out/$name.config"
    cp "$out/$name/zephyr/zephyr.dts" "$out/$name.dts"
    cp "$out/$name/zephyr/zephyr.map" "$out/$name.map"
    if grep -Eq 'warning: .*was assigned the value|Kconfig:[0-9]+: warning:' "$out/$name.log"; then
        echo "Unexpected Kconfig warning detected in $name.log" >&2; return 1
    fi
    python3 scripts/check-rom-libc.py "$out/$name" --report "$out/$name.rom-libc.json"
    sha256sum "$out/$name/zephyr/zephyr.elf" "$out/$name/zephyr/zephyr.bin" > "$out/$name.sha256"
    {
        printf '=== %s ===\n' "$name"
        grep -E '^[[:space:]]*(FLASH|IRAM|DRAM|iram0_0_seg|dram0_0_seg|irom0_0_seg|drom0_0_seg|rtc_[a-z_]+_seg|RTC_FAST|RTC_SLOW|IDT_LIST):' "$out/$name.log" || true
    } >> "$out/memory-summary.txt"
    case "$name" in
        motion-*|combined-*)
            for symbol in GDL_MOTION_SOURCE GDL_SENSOR_MPU6050 GDL_SENSOR_LSM303DLHC \
                          GDL_SENSOR_ADXL345 MPU6050 LIS2DH LSM303DLHC_MAGN ADXL345 LIS2DH_ODR_5; do
                grep -q "^CONFIG_${symbol}=y$" "$out/$name.config" || {
                    echo "Expected CONFIG_${symbol}=y missing from $name" >&2; return 1;
                }
            done
            ;;
    esac
    if grep -q '^CONFIG_POWER_LOGGER_SD_CSV=y$' "$out/$name.config"; then
        ! grep -q '^CONFIG_FS_FATFS_MOUNT_MKFS=y$' "$out/$name.config" || { echo 'Unsafe auto format'; return 1; }
        grep -q '^CONFIG_POWER_LOGGER_CSV_SYNC_MAX_MS=1000$' "$out/$name.config"
    fi
    if grep -q '^CONFIG_GDL_MOTION_SOURCE=y$' "$out/$name.config" && grep -q '^CONFIG_POWER_LOGGER_SD_CSV=y$' "$out/$name.config"; then
        grep -q '^CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES=50$' "$out/$name.config"
        grep -Eq 'spi-max-frequency[[:space:]]*=[[:space:]]*<[[:space:]]*(0x3d0900|4000000)[[:space:]]*>' "$out/$name.dts"
    fi
    case "$name" in
        motion-full|motion-full-nodebug|combined-full|motion-diagnostics|power-full|motion-web)
            grep -q '^CONFIG_POWER_LOGGER_WEB_STATUS=y$' "$out/$name.config" || {
                echo "Expected web feature was not enabled in $name" >&2; return 1;
            } ;;
    esac
    if grep -q '^CONFIG_POWER_LOGGER_WEB_STATUS=y$' "$out/$name.config"; then
        local web_checks=()
        case "$name" in
            motion-full|combined-full|motion-diagnostics) web_checks+=(--diagnostics --i2c) ;;
            power-full) web_checks+=(--diagnostics) ;;
        esac
        python3 scripts/check-web-config.py "$out/$name.config" "${web_checks[@]}"
        ! grep -q '^CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS=y$' "$out/$name.config" || return 1
    fi
}
run motion-full PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1 GDL_EXTRA_CONF_FILE='configs/motion_timing.conf;configs/maintenance.conf;configs/web_diagnostics.conf;configs/motion_bus_diag.conf'
if [[ "${INTEGRATED_ONLY:-0}" == 1 ]]; then exit 0; fi
run motion-full-nodebug PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1 GDL_EXTRA_CONF_FILE='configs/maintenance.conf'
run power-full PROFILE=power_logger ENABLE_WIFI=1 GDL_EXTRA_CONF_FILE='configs/maintenance.conf;configs/web_diagnostics.conf'
run combined-full PROFILE=combined_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1 GDL_EXTRA_CONF_FILE='configs/motion_timing.conf;configs/maintenance.conf;configs/web_diagnostics.conf;configs/motion_bus_diag.conf'
run motion-sd PROFILE=motion_logger ENABLE_WIFI=0 ENABLE_SD=1 ENABLE_MQTT=0 ENABLE_WEB=0 GDL_EXTRA_CONF_FILE=configs/motion_timing.conf
run motion-web PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=0 ENABLE_MQTT=0 ENABLE_WEB=1
run motion-only PROFILE=motion_logger ENABLE_WIFI=0 ENABLE_SD=0 ENABLE_MQTT=0 ENABLE_WEB=0
run motion-diagnostics PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=1 ENABLE_MQTT=1 ENABLE_WEB=1 GDL_EXTRA_CONF_FILE='configs/motion_timing.conf;configs/maintenance.conf;configs/reliability_diag.conf;configs/web_diagnostics.conf;configs/motion_bus_diag.conf'
printf '\nPASS: reliability target build matrix (no hardware checks)\n'
