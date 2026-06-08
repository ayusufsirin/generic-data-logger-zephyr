# Wiring Guide

This document describes the recommended wiring for the Generic Data Logger across multiple supported boards.

Target hardware:

- DOIT ESP32 DevKit V1 (`ESP32-WROOM-32`) or Wemos LOLIN ESP32-S2 Mini
- ACS758LCB 100A Hall current sensor module
- microSD card SPI module
- Small 5 V buck converter
- Battery voltage divider

## Supported Boards

| | DOIT ESP32 DevKit V1 | Wemos LOLIN ESP32-S2 Mini |
|---|---:|---:|
| MCU | ESP32-WROOM-32 | ESP32-S2 |
| Built-in USB-UART | Yes (CP2102/CH340) | No — external TTL adapter required |
| Current ADC pin | GPIO34 (ADC1 CH6) | GPIO1 (ADC0 CH0) |
| Voltage ADC pin | GPIO35 (ADC1 CH7) | GPIO2 (ADC0 CH1) |
| SD SPI bus | `spi3` | `spi2` |
| SD SCK | GPIO18 | GPIO12 |
| SD MISO | GPIO19 | GPIO13 |
| SD MOSI | GPIO23 | GPIO11 |
| SD CS | GPIO5 | GPIO10 |

## DOIT ESP32 DevKit V1

The DOIT ESP32 DevKit V1 has a built-in USB-UART bridge. Connect the board to your PC with a USB cable for flashing and serial monitoring. No additional adapters are required.

### Recommended pin assignment

| Function | DevKit V1 pin | Connected module pin / node | Notes |
|---|---:|---|---|
| Current ADC input | `GPIO34` | Midpoint of ACS758 output divider | `ADC1` channel 6. Input-only pin. |
| Battery voltage ADC input | `GPIO35` | Midpoint of battery voltage divider | `ADC1` channel 7. Input-only pin. |
| microSD SCK / CLK | `GPIO18` | SD `SCK` / `CLK` | Board `spi3` clock pin. |
| microSD MISO | `GPIO19` | SD `MISO` | Board `spi3` MISO pin. |
| microSD MOSI | `GPIO23` | SD `MOSI` | Board `spi3` MOSI pin. |
| microSD CS | `GPIO5` | SD `CS` | Keep this idle high during boot. |
| Common ground | `GND` | Battery -, buck -, ACS758 GND, SD GND | All low-voltage grounds must be common. |
| 5 V input | `5V` / `VIN` | Buck converter 5 V output | Confirm board silk before wiring. |
| 3.3 V output | `3V3` | Only low-current 3.3 V peripherals if needed | Do not feed battery voltage here. |

### Full wiring summary

```text
HIGH CURRENT SIDE
=================
Battery +  ->  ACS758 high-current path  ->  ESC +
Battery -  -------------------------------->  ESC -

LOW VOLTAGE POWER
=================
Battery +  ->  Buck IN+
Battery -  ->  Buck IN-
Buck OUT+  ->  ESP32 DevKit V1 5V/VIN
Buck OUT-  ->  ESP32 DevKit V1 GND

ACS758 SIGNAL
=============
ESP32 DevKit V1 5V/VIN -> ACS758 VCC
ESP32 DevKit V1 GND    -> ACS758 GND
ACS758 OUT             -> 10k/10k divider midpoint -> ESP32 GPIO34

BATTERY VOLTAGE SIGNAL
======================
Battery + -> 100k -> divider midpoint -> ESP32 GPIO35
Divider midpoint -> 10k -> GND

MICRO SD SPI
============
GPIO18 -> SD SCK/CLK
GPIO19 -> SD MISO
GPIO23 -> SD MOSI
GPIO5  -> SD CS
GND    -> SD GND
VCC    -> SD VCC, according to module requirement
```

## Wemos LOLIN ESP32-S2 Mini

The LOLIN ESP32-S2 Mini does not have a built-in USB-UART bridge. You must use an external TTL serial adapter wired to the board's UART0 pins for flashing and serial monitoring. The board is powered via the buck converter.

### Recommended pin assignment

| Function | LOLIN S2 Mini pin | Connected module pin / node | Notes |
|---|---:|---|---|
| Current ADC input | `GPIO1` | Midpoint of ACS758 output divider | `ADC0` channel 0. |
| Battery voltage ADC input | `GPIO2` | Midpoint of battery voltage divider | `ADC0` channel 1. |
| microSD SCK / CLK | `GPIO12` | SD `SCK` / `CLK` | Board `spi2` clock pin. |
| microSD MISO | `GPIO13` | SD `MISO` | Board `spi2` MISO pin. |
| microSD MOSI | `GPIO11` | SD `MOSI` | Board `spi2` MOSI pin. |
| microSD CS | `GPIO10` | SD `CS` | |
| Common ground | `GND` | Battery -, buck -, ACS758 GND, SD GND, TTL adapter GND | All low-voltage grounds must be common. |
| 5 V input | `5V` / `VIN` | Buck converter 5 V output | Confirm board silk before wiring. |
| 3.3 V output | `3V3` | Only low-current 3.3 V peripherals if needed | Do not feed battery voltage here. |
| TTL UART RX | `GPIO17` | TTL adapter TX | UART0 receive. |
| TTL UART TX | `GPIO16` | TTL adapter RX | UART0 transmit. |

### Full wiring summary

```text
HIGH CURRENT SIDE
=================
Battery +  ->  ACS758 high-current path  ->  ESC +
Battery -  -------------------------------->  ESC -

LOW VOLTAGE POWER
=================
Battery +  ->  Buck IN+
Battery -  ->  Buck IN-
Buck OUT+  ->  LOLIN S2 Mini 5V/VIN
Buck OUT-  ->  LOLIN S2 Mini GND

ACS758 SIGNAL
=============
LOLIN S2 Mini 5V/VIN -> ACS758 VCC
LOLIN S2 Mini GND    -> ACS758 GND
ACS758 OUT           -> 10k/10k divider midpoint -> LOLIN S2 Mini GPIO1

BATTERY VOLTAGE SIGNAL
======================
Battery + -> 100k -> divider midpoint -> LOLIN S2 Mini GPIO2
Divider midpoint -> 10k -> GND

MICRO SD SPI
============
GPIO12 -> SD SCK/CLK
GPIO13 -> SD MISO
GPIO11 -> SD MOSI
GPIO10 -> SD CS
GND    -> SD GND
VCC    -> SD VCC, according to module requirement

SERIAL MONITORING (EXTERNAL TTL ADAPTER)
========================================
TTL adapter TX  ->  LOLIN S2 Mini GPIO17
TTL adapter RX  ->  LOLIN S2 Mini GPIO16
TTL adapter GND ->  LOLIN S2 Mini GND
TTL adapter VCC ->  NOT CONNECTED
```

### External TTL UART adapter wiring

The LOLIN ESP32-S2 Mini has no built-in USB-UART. You must connect an external 3.3 V TTL serial adapter to the board's UART0 pins for flashing and serial monitoring. A 3.3 V adapter is required because the LOLIN S2 Mini uses 3.3 V logic.

> **Warning:** Do not connect the TTL adapter VCC pin to the LOLIN S2 Mini. The board receives power from the buck converter. Connecting VCC from the adapter could cause damage.

| TTL adapter pin | LOLIN S2 Mini pin | Notes |
|---|---:|---|
| TX | `GPIO17` | Connect to the adapter TX pin. |
| RX | `GPIO16` | Connect to the adapter RX pin. |
| GND | `GND` | Common ground is required for serial communication. |
| VCC | — | Do not connect. The board is powered via the buck converter. |

Connect the TTL adapter to your PC via USB. The adapter appears as a serial port (e.g. `/dev/ttyUSB0` on Linux, `COMx` on Windows). Use your serial terminal or flashing tool at the adapter's baud rate.

## High-current power path

The high-current ESC path must not go through the ESP32 board or a breadboard.

```text
Battery +  --->  ACS758 high-current input  --->  ACS758 high-current output  --->  ESC +
Battery -  --------------------------------------------------------------->  ESC -
```

The ACS758 module labels vary by seller. You may see names such as `IP+`, `IP-`, `VIN`, `VOUT`, `B+`, `P+`, `IN+`, or `OUT+`. The important point is that the battery positive wire must pass through the ACS758 high-current copper path before it reaches the ESC positive wire.

If the measured current becomes negative while the motor is drawing current, either reverse the high-current direction through the ACS758 module or invert the current sensor sensitivity in firmware later.

## Low-voltage power wiring

Use the buck converter to power the ESP32 board and the 5 V sensor/module rail.

```text
Battery +  --->  Buck IN+
Battery -  --->  Buck IN-

Buck OUT+  --->  ESP32 5V / VIN
Buck OUT-  --->  ESP32 GND
```

Before connecting the board, power the buck converter from the battery and adjust its output to about `5.0 V` with a multimeter.

Recommended low-voltage common ground:

```text
Battery -
  |
  +-- ESC -
  +-- Buck IN-
  +-- Buck OUT-
  +-- ESP32 GND
  +-- ACS758 GND
  +-- microSD GND
  +-- voltage divider bottom resistor
```

## ACS758 analog output wiring

The ACS758 module is normally powered from 5 V. Its analog output can therefore exceed the ESP32 ADC input range. Use a `10 kΩ / 10 kΩ` divider before the ADC input.

```text
ESP32 5V / VIN  --->  ACS758 VCC
ESP32 GND       --->  ACS758 GND

ACS758 OUT  --->  10 kΩ  --->  ADC_CURRENT_NODE  --->  ESP32 GPIO34 (DOIT) / GPIO1 (LOLIN S2 Mini)
                                |
                                +-- 10 kΩ ---> GND
                                |
                                +-- 100 nF ---> GND   optional low-pass filter
```

Firmware assumption:

```text
CONFIG_POWER_LOGGER_CURRENT_OUTPUT_DIVIDER_MILLI=2000
```

This means the ADC sees half of the real ACS758 output voltage, and the firmware multiplies the ADC millivolts by `2.0` before applying the ACS758 sensitivity.

## ACS758 100B powered from 3.3 V with direct ADC connection

If your exact sensor is an `ACS758 100B` and you power the sensor from the LOLIN S2 Mini `3V3` rail, the sensor output becomes ratiometric to `3.3 V` instead of `5 V`.

That changes two important points:

1. The zero-current output is near `VCC / 2`, so it is around `1.65 V` instead of `2.5 V`.
2. The sensitivity scales down with supply voltage. A `100B` part is typically `20 mV/A` at `5.0 V`, so at `3.3 V` it is approximately `13.2 mV/A`.

With that wiring, the ADC can be connected directly:

```text
LOLIN S2 Mini 3V3  --->  ACS758 VCC
LOLIN S2 Mini GND  --->  ACS758 GND
ACS758 OUT         --->  LOLIN S2 Mini GPIO1
```

Firmware changes for this direct-connection case:

```text
CONFIG_POWER_LOGGER_CURRENT_OUTPUT_DIVIDER_MILLI=1000
CONFIG_POWER_LOGGER_CURRENT_ZERO_MV=1650
CONFIG_POWER_LOGGER_CURRENT_SENSITIVITY_UV_PER_A=13200
```

Keep boot-time zero calibration enabled. It will measure the actual idle output on your board and correct small sensor offset errors automatically.

This direct-3.3-V setup is only appropriate when the sensor output always stays inside the ESP32 ADC input range. If your module is intended for `5 V` operation, or if you want the repo's default wiring and calibration values, use the `5V + 10k/10k divider` method above instead.

## Battery voltage divider wiring

For direct ESP32 measurement, use `100 kΩ` top and `10 kΩ` bottom. This gives an 11:1 divider and keeps a fully charged 6S LiPo near `2.29 V` at the ADC input, which fits the classic ESP32 overlay's `12 dB` attenuation setup.

```text
Battery +  --->  100 kΩ  --->  ADC_VOLTAGE_NODE  --->  ESP32 GPIO35 (DOIT) / GPIO2 (LOLIN S2 Mini)
                                |
                                +-- 10 kΩ ---> GND
                                |
                                +-- 100 nF ---> GND   optional low-pass filter
```

Firmware defaults:

```text
CONFIG_POWER_LOGGER_VOLTAGE_R_TOP_OHM=100000
CONFIG_POWER_LOGGER_VOLTAGE_R_BOTTOM_OHM=10000
```

Approximate ADC node voltages with the `100 kΩ / 10 kΩ` divider:

| Battery | Fully charged voltage | ADC node voltage |
|---|---:|---:|
| 2S LiPo | 8.4 V | 0.76 V |
| 3S LiPo | 12.6 V | 1.15 V |
| 4S LiPo | 16.8 V | 1.53 V |
| 6S LiPo | 25.2 V | 2.29 V |

Do not connect the battery positive wire directly to any ESP32 pin.

## microSD module wiring

Recommended SPI wiring:

```text
DOIT ESP32 DevKit V1:
  GPIO18 -> SD SCK/CLK
  GPIO19 -> SD MISO
  GPIO23 -> SD MOSI
  GPIO5  -> SD CS

Wemos LOLIN ESP32-S2 Mini:
  GPIO12 -> SD SCK/CLK
  GPIO13 -> SD MISO
  GPIO11 -> SD MOSI
  GPIO10 -> SD CS

Common:
  GND    -> SD GND
  VCC    -> SD VCC, according to module requirement
```

For the SD module power pin, follow the exact silk screen and product documentation of the module you bought:

- If the module has `VCC` and an onboard regulator/level shifter, it is commonly powered from 5 V.
- If the module explicitly has a `3V3` supply pin and the documentation allows 3.3 V operation, it can be powered from `3V3`.
- The ESP32 GPIO logic is 3.3 V, so never drive ESP32 pins with 5 V logic.

## Pre-power checklist

Before the board is connected:

1. Confirm buck output is about `5.0 V`.
2. Confirm `ADC_VOLTAGE_NODE` is below the intended ADC maximum at the highest battery voltage.
3. Confirm `ADC_CURRENT_NODE` is below the intended ADC maximum when the ACS758 is powered and idle.
4. Confirm all low-voltage grounds are common.
5. Confirm the ESC high-current path does not pass through jumper wires or breadboards.
6. Remove the propeller or mechanically secure the motor during tests.

## First firmware test order

Recommended test order:

1. Flash fake-ADC firmware and verify serial console output.
2. Wire only buck power and the ESP32 board; verify boot.
3. Wire the voltage divider only; build real ADC firmware and verify voltage ADC readings.
4. Wire the ACS758 signal only; verify current zero calibration while the motor is idle.
5. Connect the ESC high-current path through ACS758 with the propeller removed.
6. Enable SD logging.
7. Add MQTT/web telemetry later.
