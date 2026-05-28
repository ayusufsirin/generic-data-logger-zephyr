# Wiring Guide

This document describes the recommended wiring for the first hardware revision of the Generic Data Logger.

Target hardware:

- DOIT ESP32 DevKit V1 (`ESP32-WROOM-32`)
- ACS758LCB 100A Hall current sensor module
- microSD card SPI module
- Small 5 V buck converter
- Battery voltage divider

The recommended pin plan keeps the analog inputs on classic ESP32 `ADC1` pins because `ADC2` is commonly shared with Wi-Fi. On this board `GPIO34` and `GPIO35` are input-only, which makes them good dedicated analog sense inputs. The recommended SPI plan follows the board's default `spi3` mapping on `GPIO18/GPIO19/GPIO23/GPIO5`.

## Recommended DOIT ESP32 DevKit V1 pin assignment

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

## High-current power path

The high-current ESC path must not go through the ESP32 board or a breadboard.

```text
Battery +  --->  ACS758 high-current input  --->  ACS758 high-current output  --->  ESC +
Battery -  --------------------------------------------------------------->  ESC -
```

The ACS758 module labels vary by seller. You may see names such as `IP+`, `IP-`, `VIN`, `VOUT`, `B+`, `P+`, `IN+`, or `OUT+`. The important point is that the battery positive wire must pass through the ACS758 high-current copper path before it reaches the ESC positive wire.

If the measured current becomes negative while the motor is drawing current, either reverse the high-current direction through the ACS758 module or invert the current sensor sensitivity in firmware later.

## Low-voltage power wiring

Use the buck converter to power the DevKit V1 and the 5 V sensor/module rail.

```text
Battery +  --->  Buck IN+
Battery -  --->  Buck IN-

Buck OUT+  --->  ESP32 DevKit V1 5V / VIN
Buck OUT-  --->  ESP32 DevKit V1 GND
```

Before connecting the board, power the buck converter from the battery and adjust its output to about `5.0 V` with a multimeter.

Recommended low-voltage common ground:

```text
Battery -
  |
  +-- ESC -
  +-- Buck IN-
  +-- Buck OUT-
  +-- ESP32 DevKit V1 GND
  +-- ACS758 GND
  +-- microSD GND
  +-- voltage divider bottom resistor
```

## ACS758 analog output wiring

The ACS758 module is normally powered from 5 V. Its analog output can therefore exceed the ESP32 ADC input range. Use a `10 kΩ / 10 kΩ` divider before the ADC input.

```text
ESP32 DevKit V1 5V / VIN  --->  ACS758 VCC
ESP32 DevKit V1 GND       --->  ACS758 GND

ACS758 OUT  --->  10 kΩ  --->  ADC_CURRENT_NODE  --->  ESP32 GPIO34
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

## Battery voltage divider wiring

For direct ESP32 measurement, use `100 kΩ` top and `10 kΩ` bottom. This gives an 11:1 divider and keeps a fully charged 6S LiPo near `2.29 V` at the ADC input, which fits the classic ESP32 overlay's `12 dB` attenuation setup.

```text
Battery +  --->  100 kΩ  --->  ADC_VOLTAGE_NODE  --->  ESP32 GPIO35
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
ESP32 GPIO18  --->  microSD SCK / CLK
ESP32 GPIO19  --->  microSD MISO
ESP32 GPIO23  --->  microSD MOSI
ESP32 GPIO5   --->  microSD CS
ESP32 GND     --->  microSD GND
```

For the SD module power pin, follow the exact silk screen and product documentation of the module you bought:

- If the module has `VCC` and an onboard regulator/level shifter, it is commonly powered from 5 V.
- If the module explicitly has a `3V3` supply pin and the documentation allows 3.3 V operation, it can be powered from `3V3`.
- The ESP32 GPIO logic is 3.3 V, so never drive ESP32 pins with 5 V logic.

Because `GPIO5` is a classic ESP32 strapping pin, avoid external circuitry that forces SD `CS` low during reset.

## Full wiring summary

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

## Pre-power checklist

Before the DevKit V1 is connected:

1. Confirm buck output is about `5.0 V`.
2. Confirm `ADC_VOLTAGE_NODE` is below the intended ADC maximum at the highest battery voltage.
3. Confirm `ADC_CURRENT_NODE` is below the intended ADC maximum when the ACS758 is powered and idle.
4. Confirm all low-voltage grounds are common.
5. Confirm the ESC high-current path does not pass through jumper wires or breadboards.
6. Remove the propeller or mechanically secure the motor during tests.

## First firmware test order

Recommended test order:

1. Flash fake-ADC firmware and verify serial console output.
2. Wire only buck power and the DevKit V1; verify boot.
3. Wire the voltage divider only; build real ADC firmware and verify voltage ADC readings.
4. Wire the ACS758 signal only; verify current zero calibration while the motor is idle.
5. Connect the ESC high-current path through ACS758 with the propeller removed.
6. Enable SD logging.
7. Add MQTT/web telemetry later.
