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
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic \
  -Iapp/include tests/host/motion_format_test.c app/src/util/motion_format.c \
  -o "$tmp/motion_format_test"
"$tmp/motion_format_test" > "$tmp/motion_format.out"
python3 - "$tmp/motion_format.out" <<'PY'
import csv, json, sys
from pathlib import Path
lines = Path(sys.argv[1]).read_text().splitlines()
header, row = list(csv.reader(lines[:2]))
assert len(header) == len(row) == 24
assert row[3] == '1' and row[5:8] == ['-0.001', '0.000', '9.810']
assert all(v == '' for v in row[8:])
x = json.loads(lines[2])
assert x['mpu6050_accel']['xyz'] == [-0.001, 0, 9.81]
assert x['lsm303dlhc_mag']['valid'] is False and x['lsm303dlhc_mag']['xyz'] is None
assert 'adxl345_accel' not in x
print('PASS: motion CSV/JSON, masks, missing groups, unit fields and buffer bounds')
PY
python3 tests/host/check_build_profiles.py
python3 tests/host/check_motion_driver_config.py
python3 tests/host/check_web_config.py
python3 tests/host/check_hal_backport.py
python3 tests/host/check_rom_libc.py
python3 tests/host/check_west_provenance.py
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic \
  -Itests/host/reliability/include -Iapp/include \
  tests/host/reliability/storage_fs_test.c app/src/storage_fs.c -o "$tmp/storage_fs_test"
"$tmp/storage_fs_test"
