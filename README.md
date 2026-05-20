# Generic Data Logger Zephyr

A lightweight Zephyr RTOS data logger project for the ESP32-S2 Mini.

The current hardware target is an RC/ESC power logger:

- ESP32-S2 Mini
- ACS758 Hall current sensor
- Battery voltage divider
- microSD module for future CSV logging
- Optional future MQTT/web telemetry

The project intentionally follows a simple **blinky-style Docker workflow**:

- no custom Docker image
- no Docker Compose
- no `zdev` wrapper
- no hidden Docker volumes
- Zephyr workspace lives directly inside this project directory

The firmware code is still modular, so future patches can add real ADC, SD card logging, MQTT, and web status without rewriting the project.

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

All following commands are intended to run **inside** the Docker shell, unless noted otherwise.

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
west build -b esp32s2_lolin_mini app -d build/esp32s2_lolin_mini
```

The default firmware uses a fake ADC backend, so it can be built and flashed before the sensors are wired.

## Flash

Put the ESP32-S2 Mini in bootloader mode if needed, then run:

```bash
ESP_DEVICE=/dev/ttyACM0 ./scripts/flash.sh
```

If your device path is different, check it on the host or inside Docker:

```bash
ls /dev/ttyACM* /dev/ttyUSB*
```

ESP32-S2 bootloader sequence usually is:

```text
Hold BOOT
Press/release RESET
Release BOOT
Run flash command
Press RESET after flashing if the app does not start automatically
```

## Monitor serial output

```bash
ESP_DEVICE=/dev/ttyACM0 ./scripts/monitor.sh
```

Expected output is periodic sample data from the fake ADC backend.

## Real ADC build

The real ADC build is prepared but still expected to be refined after the first hardware test.

```bash
./scripts/build-real-adc.sh
```

This uses:

```text
app/configs/real_adc.conf
app/overlays/esp32s2_lolin_mini_real_adc.overlay.example
```

After the ADC overlay is validated, the `.example` overlay can become the normal overlay for the real hardware.

## Wiring

See:

```text
docs/wiring.md
```

Current planned pin map:

| Function | ESP32-S2 Mini pin |
| --- | --- |
| ACS758 current ADC | GPIO1 |
| Battery voltage ADC | GPIO2 |
| SD SCK | GPIO7 |
| SD MISO | GPIO9 |
| SD MOSI | GPIO11 |
| SD CS | GPIO12 |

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
- ACS758 conversion layer
- voltage divider conversion layer
- energy integration in mAh/Wh
- UART/console sample output
- SD/MQTT/web sink placeholders

Next recommended patch sequence:

1. Validate ESP32-S2 Mini console flashing.
2. Enable real ADC raw readings on GPIO1/GPIO2.
3. Add SD card mount and CSV logging.
4. Add MQTT telemetry.
5. Add local web status endpoint.
