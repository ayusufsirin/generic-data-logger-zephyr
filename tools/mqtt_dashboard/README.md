# MQTT Dashboard

Host-side MQTT broker and live dashboard for `generic-data-logger-zephyr`.

## What It Does

- serves a web UI on `http://127.0.0.1:8080`
- listens as an MQTT broker on `0.0.0.0:1883`
- accepts power logger publishes on the board's configured topic
- shows live voltage, current, power, energy, and raw ADC history

## Run

```bash
python3 tools/mqtt_dashboard/server.py
```

Custom ports:

```bash
python3 tools/mqtt_dashboard/server.py --http-port 8081 --mqtt-port 1884
```

## Current Firmware Assumption

The current firmware config in [app/configs/mqtt_ap.conf](../../app/configs/mqtt_ap.conf)
publishes to:

- broker IP: `192.168.4.11`
- broker port: `1883`
- topic: `power/sample`
- client id: `generic-data-logger`

That means:

- the host should connect to the ESP32 access point
- the host should receive `192.168.4.11`
- this dashboard should be running on that host

If the host gets a different AP-side IP, update
`CONFIG_POWER_LOGGER_MQTT_BROKER_IPV4` in [app/configs/mqtt_ap.conf](../../app/configs/mqtt_ap.conf)
and rebuild/reflash.

## Expected Sample Shape

The frontend is wired to the JSON payload produced by
[app/src/sinks/mqtt_sink.c](../../app/src/sinks/mqtt_sink.c):

```json
{
  "time_ms": 123456,
  "voltage_v": 12.345,
  "current_a": 4.321,
  "power_w": 53.349,
  "mah": 78.901,
  "wh": 0.973,
  "raw_current_mv": 1812,
  "raw_voltage_mv": 2074
}
```
