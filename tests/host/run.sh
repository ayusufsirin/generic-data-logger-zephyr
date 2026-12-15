#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic \
  -Itests/host/include -Iapp/include \
  tests/host/power_regression.c app/src/sampler.c app/src/energy_meter.c \
  app/src/sensors/sensor_current_acs758.c \
  app/src/sensors/sensor_voltage_divider.c app/src/util/format_utils.c \
  -lm -o "$tmp/power_regression"
"$tmp/power_regression"
python3 tests/host/check_legacy_contract.py
