#!/usr/bin/env bash
# Test-only baseline gate; run within the existing Zephyr workspace/container.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
command -v west >/dev/null || { echo 'west is required; enter ./docker-shell.sh' >&2; exit 1; }
command -v cmake >/dev/null
command -v ninja >/dev/null
out=${VALIDATION_DIR:-build/baseline-validation}
mkdir -p "$out"
{
  git rev-parse HEAD
  west --version
  cmake --version
  ninja --version
  git -C zephyr rev-parse HEAD
  git -C zephyr describe --tags --always
  printf 'ZEPHYR_SDK_INSTALL_DIR=%s\n' "${ZEPHYR_SDK_INSTALL_DIR:-unset}"
} > "$out/environment.txt"
west manifest --freeze > "$out/west-manifest.yml"
# The baseline helper selects this board and ADC overlay; explicitly clear
# caller overrides so the matrix is reproducible.
west build -s app -b esp32s2_lolin_mini -d "$out/fake" -p always \
  2>&1 | tee "$out/fake.log"
for wifi in 0 1; do
  env -u EXTRA_CONF_FILE -u EXTRA_DTC_OVERLAY_FILE \
    BOARD=esp32s2_lolin_mini ENABLE_WIFI="$wifi" BUILD_DIR="$out/real-wifi-$wifi" \
    ./scripts/build.sh 2>&1 | tee "$out/real-wifi-$wifi.log"
done
printf 'PASS: all three baseline builds\n'
