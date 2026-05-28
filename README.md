# Generic Data Logger Zephyr

A lightweight Zephyr RTOS data logger project for the DOIT ESP32 DevKit V1 (`ESP32-WROOM-32`).

The current hardware target is an RC/ESC power logger:

- DOIT ESP32 DevKit V1
- ACS758 Hall current sensor
- Battery voltage divider
- microSD module for future CSV logging
- Optional future MQTT/web telemetry

The project intentionally follows a simple Docker workflow:

- no custom Docker image
- no Docker Compose
- no `zdev` wrapper
- no hidden Docker volumes
- Zephyr workspace lives directly inside this project directory

The firmware code is still modular, so future patches can add SD card logging, MQTT, and web status without rewriting the project.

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
│   └── wiring.md
└── scripts/
    ├── init-workspace.sh
    ├── build.sh
    ├── rebuild.sh
    ├── build-real-adc.sh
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

## Build the default fake-ADC firmware

```bash
./scripts/build.sh
```

Equivalent manual command:

```bash
west build -b doit_esp32_devkit_v1/esp32/procpu app \
  -d build/doit_esp32_devkit_v1_esp32_procpu
```

The default firmware uses a fake ADC backend, so it can be built and flashed before the sensors are wired.

To target a different board later, override `BOARD=...` when calling the helper scripts.

## Flash

Classic ESP32 DevKit boards usually appear as `/dev/ttyUSB0` or `/dev/ttyUSB1` because they use a USB-to-UART bridge.

```bash
ESP_DEVICE=/dev/ttyUSB0 ./scripts/flash.sh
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
ESP_DEVICE=/dev/ttyUSB0 ./scripts/monitor.sh
```

Expected output is periodic sample data from the fake ADC backend.

## Real ADC build

The real ADC path is prepared for the DevKit V1 wiring plan in `docs/wiring.md`.

```bash
./scripts/build-real-adc.sh
```

This uses:

```text
app/configs/real_adc.conf
app/overlays/doit_esp32_devkit_v1_esp32_procpu_real_adc.overlay.example
```

The example overlay enables classic ESP32 `ADC1` inputs on `GPIO34` and `GPIO35`, while avoiding `ADC2` so Wi-Fi-related conflicts are avoided.

## Wiring

See:

```text
docs/wiring.md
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

- modular sample structure
- fake ADC backend
- classic ESP32 real ADC overlay example
- ACS758 conversion layer
- voltage divider conversion layer
- energy integration in mAh/Wh
- UART/console sample output
- SD/MQTT/web sink placeholders

Next recommended patch sequence:

1. Validate DevKit V1 flashing and console output.
2. Validate real ADC readings on GPIO34/GPIO35.
3. Add SD card mount and CSV logging.
4. Add MQTT telemetry.
5. Add local web status endpoint.
