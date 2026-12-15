# Generic Data Logger Zephyr

A lightweight Zephyr RTOS data logger project for ESP32-class Zephyr boards.

**Reliability candidate:** read [qualification and limitations](docs/reliability-hardening.md) before flashing. Remote writes/OTA are disabled; this branch is not a release.

The current hardware targets for the RC/ESC power logger are:

- Wemos LOLIN ESP32-S2 Mini
- DOIT ESP32 DevKit V1
- ACS758 Hall current sensor
- Battery voltage divider
- microSD module for CSV logging
- ESP32 AP with MQTT and local web status

The project intentionally follows a simple Docker workflow:

- no custom Docker image
- no Docker Compose
- no `zdev` wrapper
- no hidden Docker volumes
- Zephyr workspace lives directly inside this project directory

The helper scripts default to the `esp32s2_lolin_mini` board and this feature set:

- real ADC
- SD CSV logging
- ESP32 AP mode
- MQTT telemetry
- captive-portal web dashboard on the AP
- one `led0` pulse per recorded sample when the board exposes a user LED

UART status output is enabled in the default `esp32s2_lolin_mini` helper build
and can be added to other build variants with an extra config fragment.

## Directory layout

```text
generic-data-logger-zephyr/
├── docker-shell.sh
├── app/
│   ├── CMakeLists.txt
│   ├── Kconfig
│   ├── prj.conf
│   ├── boards/
│   ├── configs/
│   ├── include/
│   ├── overlays/
│   └── src/
├── docs/
│   ├── sd-card.md
│   └── wiring.md
└── scripts/
    ├── init-workspace.sh
    ├── build.sh
    ├── flash.sh
    ├── monitor.sh
    └── init-repo.sh
```

## Start the Docker shell

From the project root:

```bash
./docker-shell.sh
```

All following commands are intended to run inside the Docker shell unless noted otherwise.

## Initialize Zephyr workspace

```bash
./scripts/init-workspace.sh
```

By default this uses:

```text
ZEPHYR_REF=v4.4.0
```

To use another Zephyr revision:

```bash
ZEPHYR_REF=v4.3.0 ./scripts/init-workspace.sh
```

This creates the Zephyr workspace folders in the project directory:

```text
.west/
zephyr/
modules/
tools/
bootloader/
```

These paths are ignored by Git.

## Build the production firmware

```bash
./scripts/build.sh
```

Equivalent manual command for the default helper-script target:

```bash
west build -s app -b esp32s2_lolin_mini \
  -d build/esp32s2_lolin_mini -p always -- \
  -DEXTRA_CONF_FILE=configs/real_adc.conf\;configs/acs758_100b_3v3_direct.conf\;configs/sd_csv.conf\;configs/mqtt_ap.conf\;configs/web_status.conf\;configs/uart_status.conf\;configs/ota.conf \
  -DEXTRA_DTC_OVERLAY_FILE=overlays/esp32s2_lolin_mini_real_adc.overlay.example
```

To target a different board, override `BOARD=...` when calling the helper scripts. For example:

```bash
BOARD='doit_esp32_devkit_v1/esp32/procpu' ./scripts/build.sh
```

To enable UART status output on boards or build variants that do not already
include it by default:

```bash
EXTRA_CONF_FILE='configs/real_adc.conf;configs/acs758_100b_3v3_direct.conf;configs/sd_csv.conf;configs/mqtt_ap.conf;configs/web_status.conf;configs/uart_status.conf;configs/ota.conf' \
./scripts/build.sh
```

If you are using an `ESP32-S2 LOLIN Mini` with an `ACS758 100B` powered from `3.3 V` and wired directly to `GPIO1`, add `configs/acs758_100b_3v3_direct.conf` to `EXTRA_CONF_FILE` so the current-sensor calibration matches that wiring.

That bench mode prints periodic `power_logger_uart_sink: status:` lines with the latest voltage, current, power, and raw ADC readings.

The activity LED pulse width defaults to 20 ms and follows the same sample cadence as `CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS`.

## Deploy the AP dashboard

Connect to `Generic-Data-Logger` and open `http://192.168.4.1/`. The embedded
native HTTP dashboard supports live measurements, health counters and closed
CSV downloads without requiring SD-hosted web assets. See [Web UI](docs/web-ui.md).
Remote uploads, deletion, firmware updates and browser calibration are disabled
in this candidate; physical UART maintenance is available with
`configs/maintenance.conf`.

## Flash

For the default `esp32s2_lolin_mini` target, `scripts/flash.sh` uses
`/dev/ttyACM0` unless you override `ESP_DEVICE=...`.

Classic ESP32 DevKit boards usually appear as `/dev/ttyUSB0` or `/dev/ttyUSB1`
because they use a USB-to-UART bridge.

```bash
ESP_DEVICE=/dev/ttyACM0 ./scripts/flash.sh
```

If your device path is different, check it on the host or inside Docker:

```bash
ls /dev/ttyUSB* /dev/ttyACM*
```

Typical ESP32 bootloader sequence:

```text
Hold BOOT
Press/release EN or RESET
Release BOOT
Run flash command
Press EN or RESET once after flashing if the app does not start automatically
```

## Monitor serial output

```bash
ESP_DEVICE=/dev/ttyACM0 ./scripts/monitor.sh
```

Expected output depends on build mode:

- production build: web, SD, and MQTT activity; little or no UART output
- bench UART status build: periodic `power_logger_uart_sink: status:` lines with the latest `V=...` and `I=...` levels

## Docs

Hardware wiring:

```text
docs/wiring.md
```

SD card preparation:

```text
docs/sd-card.md
```

Web UI, OTA, and log management:

```text
docs/web-ui.md
```

Current planned pin map:

| Function | DOIT ESP32 DevKit V1 pin |
| --- | --- |
| ACS758 current ADC | GPIO34 |
| Battery voltage ADC | GPIO35 |
| SD SCK | GPIO18 |
| SD MISO | GPIO19 |
| SD MOSI | GPIO23 |
| SD CS | GPIO5 |

## Git workflow

Initialize your repo after extracting the zip:

```bash
./scripts/init-repo.sh
```

After this initial zip, future changes can be delivered as normal patches:

```bash
git apply 000X-some-feature.patch
```

## Current firmware state

Implemented:

- real ADC sampling on supported board-specific input pins
- ACS758 conversion layer
- voltage divider conversion layer
- energy integration in mAh/Wh
- SD CSV logging
- ESP32 AP mode
- MQTT telemetry
- captive-portal web dashboard with `/status.json`
- embedded read-only dashboard and closed CSV list/download
- optional physical UART maintenance and power calibration
- remote firmware updates disabled pending bootloader qualification
- optional bench-only UART status sink
- optional per-sample `led0` activity pulse

### Modular motion logger (integration candidate)

See [docs/motion_logger.md](docs/motion_logger.md) for configuration, wiring,
build/flash commands and validation status. Existing power build remains the default.
