# Wiring Guide

This document describes the recommended wiring for the first hardware revision of the Generic Data Logger.

Target hardware:

- ESP32-S2 Mini / LOLIN S2 Mini class board
- ACS758LCB 100A Hall current sensor module
- microSD card SPI module
- Small 5 V buck converter
- Battery voltage divider

The recommended pin plan intentionally keeps the analog inputs on ESP32-S2 `ADC1` pins, because `ADC2` is usually shared with Wi-Fi on ESP devices. The S2 Mini exposes ADC-capable GPIOs on GPIO1-GPIO10, and the recommended SPI pins for the LOLIN S2 Mini board definition are GPIO7/GPIO9/GPIO11/GPIO12.

## Recommended ESP32-S2 Mini pin assignment

| Function | ESP32-S2 Mini pin | Connected module pin / node | Notes |
|---|---:|---|---|
| Current ADC input | `GPIO1` | Midpoint of ACS758 output divider | ADC1 input. Do not connect ACS758 OUT directly if powered from 5 V. |
| Battery voltage ADC input | `GPIO2` | Midpoint of battery voltage divider | ADC1 input. Divider must keep this below the safe ADC range. |
| microSD SCK / CLK | `GPIO7` | SD `SCK` / `CLK` | Hardware SPI clock for LOLIN S2 Mini style mapping. |
| microSD MISO | `GPIO9` | SD `MISO` | SPI data from SD to ESP32-S2. |
| microSD MOSI | `GPIO11` | SD `MOSI` | SPI data from ESP32-S2 to SD. |
| microSD CS | `GPIO12` | SD `CS` | SPI chip select. |
| Common ground | `GND` | Battery -, buck -, ACS758 GND, SD GND | All low-voltage grounds must be common. |
| 5 V input | `VBUS` / `5V` | Buck converter 5 V output | Verify 5.0 V with a multimeter before connecting. |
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

Use the buck converter to power the ESP32-S2 Mini and the 5 V sensor/module rail.

```text
Battery +  --->  Buck IN+
Battery -  --->  Buck IN-

Buck OUT+  --->  ESP32-S2 Mini VBUS / 5V
Buck OUT-  --->  ESP32-S2 Mini GND
```

Before connecting the ESP32-S2 Mini, power the buck converter from the battery and adjust its output to exactly about `5.0 V` with a multimeter.

Recommended low-voltage common ground:

```text
Battery -
  |
  +-- ESC -
  +-- Buck IN-
  +-- Buck OUT-
  +-- ESP32-S2 Mini GND
  +-- ACS758 GND
  +-- microSD GND
  +-- voltage divider bottom resistor
```

## ACS758 analog output wiring

The ACS758 module is normally powered from 5 V. Its analog output can therefore exceed the ESP32-S2 ADC range. Use a 10 k / 10 k divider before the ADC input.

```text
ESP32-S2 Mini VBUS / 5V  --->  ACS758 VCC
ESP32-S2 Mini GND        --->  ACS758 GND

ACS758 OUT  --->  10 kΩ  --->  ADC_CURRENT_NODE  --->  ESP32-S2 GPIO1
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

For direct ESP32-S2 ADC measurement, use `100 kΩ` top and `10 kΩ` bottom. This gives an 11:1 divider and keeps a fully charged 6S LiPo near 2.29 V at the ADC input.

```text
Battery +  --->  100 kΩ  --->  ADC_VOLTAGE_NODE  --->  ESP32-S2 GPIO2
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

Approximate ADC node voltages with the 100 k / 10 k divider:

| Battery | Fully charged voltage | ADC node voltage |
|---|---:|---:|
| 2S LiPo | 8.4 V | 0.76 V |
| 3S LiPo | 12.6 V | 1.15 V |
| 4S LiPo | 16.8 V | 1.53 V |
| 6S LiPo | 25.2 V | 2.29 V |

Do not connect the battery positive wire directly to any ESP32-S2 pin.

## microSD module wiring

Recommended SPI wiring:

```text
ESP32-S2 GPIO7   --->  microSD SCK / CLK
ESP32-S2 GPIO9   --->  microSD MISO
ESP32-S2 GPIO11  --->  microSD MOSI
ESP32-S2 GPIO12  --->  microSD CS
ESP32-S2 GND     --->  microSD GND
```

For the SD module power pin, follow the exact silk screen and product documentation of the module you bought:

- If the module has `VCC` and an onboard regulator/level shifter, it is commonly powered from 5 V.
- If the module explicitly has a `3V3` supply pin and the documentation allows 3.3 V operation, it can be powered from `3V3`.
- The ESP32-S2 GPIO logic is 3.3 V, so never drive ESP32-S2 pins with 5 V logic.

The Motorobit microSD module description says it uses SPI and includes voltage-level conversion for easy interfacing with 3 V or 5 V devices, but still verify your exact module markings before powering it.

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
Buck OUT+  ->  ESP32-S2 VBUS/5V
Buck OUT-  ->  ESP32-S2 GND

ACS758 SIGNAL
=============
ESP32-S2 VBUS/5V -> ACS758 VCC
ESP32-S2 GND     -> ACS758 GND
ACS758 OUT       -> 10k/10k divider midpoint -> ESP32-S2 GPIO1

BATTERY VOLTAGE SIGNAL
======================
Battery + -> 100k -> divider midpoint -> ESP32-S2 GPIO2
Divider midpoint -> 10k -> GND

MICRO SD SPI
============
GPIO7  -> SD SCK/CLK
GPIO9  -> SD MISO
GPIO11 -> SD MOSI
GPIO12 -> SD CS
GND    -> SD GND
VCC    -> SD VCC, according to module requirement
```

## Pre-power checklist

Before the ESP32-S2 Mini is connected:

1. Confirm buck output is about `5.0 V`.
2. Confirm `ADC_VOLTAGE_NODE` is below the intended ADC maximum at the highest battery voltage.
3. Confirm `ADC_CURRENT_NODE` is below the intended ADC maximum when the ACS758 is powered and idle.
4. Confirm all low-voltage grounds are common.
5. Confirm the ESC high-current path does not pass through jumper wires or breadboards.
6. Remove the propeller or mechanically secure the motor during tests.

## First firmware test order

Recommended test order:

1. Flash fake-ADC firmware and verify USB console output.
2. Wire only buck power and ESP32-S2; verify boot.
3. Wire voltage divider only; build real ADC firmware and verify raw voltage ADC.
4. Wire ACS758 signal only; verify current zero calibration while motor is idle.
5. Connect the ESC high-current path through ACS758 with propeller removed.
6. Enable SD logging.
7. Add MQTT/web telemetry later.
