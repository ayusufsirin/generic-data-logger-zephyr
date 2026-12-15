# Modular motion logger — integration candidate

This is an **unverified target-build candidate**, not a release. Existing power
logger defaults remain available with `./scripts/build.sh`. The motion profile
selects MPU6050, GY-511 (assumed LSM303DLHC), ADXL345 and SD; no ADC, power
sampler, current calibration, Wi-Fi, MQTT, web or OTA unless explicitly selected.
No fusion, axis alignment, new driver stack, GUI framework or runtime plugins.

## Hardware

Use a LOLIN ESP32-S2 Mini. Existing SD wiring: CS GPIO10, MOSI GPIO11, SCK
GPIO12, MISO GPIO13. Proposed I2C0: SDA GPIO33, SCL GPIO35 at 100 kHz. Verify
actual board revision, pinctrl, GPIO availability, module marking and voltage
levels before connecting or applying power. Sensors share SDA/SCL and ground;
use 3.3 V-compatible logic and verify board-specific supply topology (GY-511
VIN regulator dropout/3.3 V rail, ADXL345 VDDIO, MPU6050 module). Do not feed
5 V logic to ESP32. AD0 low for MPU6050 0x68, ADXL345 CS high at its logic
supply and SDO low for 0x53. LSM303DLHC accel 0x19 and mag 0x1E. Interrupts
not connected. Verify total I2C pullups and SD module supply/MISO level; use
an expendable FAT32 SD card. Automatic format-on-mount disabled for motion.

## Build / flash

Run inside existing Docker shell / Zephyr workspace. First test:

```sh
./tests/host/run.sh
./docker-shell.sh
# inside container:
INTEGRATED_ONLY=1 ./scripts/check-motion-builds.sh
# if successful, flash the exact tested build:
BUILD_DIR=build/motion-validation/motion-full ./scripts/flash.sh
```

Use the board's normal boot/reset procedure. For standalone builds:

```sh
PROFILE=motion_logger ./scripts/build.sh
PROFILE=motion_logger ENABLE_WIFI=1 ./scripts/build.sh
PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=0 ENABLE_WEB=0 ./scripts/build.sh
PROFILE=motion_logger ENABLE_WIFI=1 ENABLE_SD=0 ENABLE_MQTT=0 ./scripts/build.sh
PROFILE=motion_logger MOTION_SENSORS=adxl345 ./scripts/build.sh
PROFILE=combined_logger ENABLE_WIFI=1 ./scripts/build.sh
```

`motion_logger` defaults to SD only, all three sensors, 20 ms poll period.
`ENABLE_WIFI=1` defaults MQTT and Web on, but they can independently be set to 0.
`ENABLE_SD=0` removes SD support and its nodes. The motion profile build directory
is `build/esp32s2_lolin_mini-motion_logger` (combined uses `-combined_logger`);
pass that exact path as `BUILD_DIR` to `scripts/flash.sh`. A separate build directory
is recommended for each configuration. `combined_logger` enables real ADC using
the legacy 100B calibration fragment; verify the physical sensor before use.
`GDL_EXTRA_CONF_FILE=configs/local.conf` appends overrides, for example
`CONFIG_GDL_MOTION_PERIOD_MS=100` for 10 Hz. Source selection should use
`MOTION_SENSORS` so enabled DT nodes and Kconfig agree. For direct west/custom
builds supply matching `EXTRA_CONF_FILE` and `EXTRA_DTC_OVERLAY_FILE` fragments.

Kconfig source flags: `GDL_POWER_SOURCE` (default y), `GDL_SENSOR_MPU6050`,
`GDL_SENSOR_LSM303DLHC`, `GDL_SENSOR_ADXL345`; each motion source defaults n.
No-source is rejected. Power-only UART status is still power-specific. Console
logs are diagnostic and remain available; no new UART data protocol.

## Recording and telemetry

One motion sampling thread polls selected native Zephyr sensor devices, sequentially.
MPU accel/gyro, LSM accel/mag, ADXL accel are groups in that order (mask bits 0–4).
Time is monotonic uptime milliseconds. Frame time is start-of-cycle, group time is
host read completion; values are not hardware-synchronized. Sequence skips missed
polling slots; validity bits clear when device/read fails. No stale valid data.
If no motion device is ready, startup fails with an explicit error; partial sensor
failure remains visible in group validity/counters. Nominal 50 Hz is a test target;
actual driver ODR/ranges, throughput and sample freshness must be checked.

Existing power CSV fields and MQTT topic/JSON retained. Motion uses separate
`/SD:/motion_NNNN.csv` and `motion_index.txt`; a new file is created rather than
appending to an existing file. Combined writes separate streams. Motion rows have
24 columns: time_ms, sequence, enabled_mask, valid_mask, then for each group
read time and X/Y/Z. Disabled/failed groups are empty. Accel m/s^2, gyro rad/s,
mag uT; fixed three decimal digits. Do not infer sensor accuracy from formatting.
Existing SD worker syncs after 10 records per stream. Queue is bounded; drop and
write-error counters are reported; abrupt removal or power loss can lose records.
SD logging is not a guarantee of durability until flush/sync. Never remove a card
while recording; use an expendable card for first tests and inspect files after
stopping/powering down (there is no new safe-stop UI).

MQTT uses existing external broker (default 192.168.4.11:1883 on AP network),
legacy `power/sample`, new configurable `GDL_MOTION_MQTT_TOPIC` (motion/sample).
Motion JSON includes `time_ms`, `sequence`, `enabled_mask`, `valid_mask` and
selected groups `mpu6050_accel`, `mpu6050_gyro`, `lsm303dlhc_accel`,
`lsm303dlhc_mag`, `adxl345_accel`. Each group contains `unit`, `valid`, `time_ms`,
`xyz`; disabled groups omitted, invalid groups explicitly null. QoS0 is not durable.
Web uses the same serializer at `http://192.168.4.1/api/motion`; legacy power
`/api/status` and `/status.json` remain. Motion profile uses the built-in fallback
rather than the legacy power dashboard on SD. Power calibration endpoint rejects
requests when disabled. No new sensor-specific widget yet. Wi-Fi/AP is independent
of measurement selection; AP is open by default per legacy configuration.

## Validation

Host tests exercise original power conversion/calibration/energy and CSV/JSON
formatters (including disabled/invalid groups and bounded buffers); build command
routing tests use a stub west, not a real target compile. Run the target build
matrix after the integrated build passes:

```sh
./scripts/check-motion-builds.sh
```

It captures logs, effective .config and zephyr.dts (baseline scripts retain their
own build trees). Confirm no unwanted ADC/OTA in motion, check memory usage and
individual DT nodes. This candidate has not been compiled with Zephyr v4.4.0 or
flashed by the assistant; exact driver bindings and target build remain pending.
If build fails, retain full log and isolate first faulty commit with local branch
rebase/fixup; never rewrite master or silently mark pending tests passed.

Bench gates: verify supply, I2C address/identity, one sensor then all; gravity
~9.81 m/s^2 and axis sign, gyro near zero and rotation response, magnetometer
orientation response; 10 Hz then 50 Hz. 30 min healthy run target 49–51 Hz,
P99 <=25 ms, zero SD queue drops/write errors/resets/unexplained invalid records.
Measure group skew and freshness. Test MQTT broker disconnect/reconnect and
web/SD together without blocking acquisition; separately measure MQTT drops.
No release tag until target build and hardware gates pass.
