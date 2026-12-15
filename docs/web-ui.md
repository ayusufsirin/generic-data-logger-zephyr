# Embedded dashboard — reliability candidate

The ESP32 AP exposes Zephyr v4.4.0's native HTTP/1 server on port 80. Connect to
`Generic-Data-Logger` and open `http://192.168.4.1/`. The dashboard is embedded
in firmware and does not require an SD card or `/www/index.html`.

| Method | Resource | Behavior |
|---|---|---|
| GET | `/`, `/index.html` | Embedded dashboard |
| GET | `/api/status`, `/status.json` | Latest power measurement, if enabled |
| GET | `/api/motion` | Latest motion measurement, if enabled |
| GET | `/api/health` | SD/MQTT counters and watchdog diagnostic flags |
| GET | `/api/logs` | Closed root CSV files only, if SD available |
| GET | `/logs/<filename>` | Closed log, exact length streamed, no active writers |

SD unavailable: log operations return an error, live telemetry remains available.
An active filename returns conflict, not a second handle. URLs are restricted to
`log_NNNN.csv` and `motion_NNNN.csv` (4–10 digits). Closed log downloads are
bounded by a 120 s application deadline and 3 s socket send timeout; directory
listing by 10 s. Native HTTP currently has two client slots, a 10 s inactivity
limit and a single server thread; these limits do not guarantee concurrent long
transfers. HTTP is experimental in this Zephyr version and needs target testing.

Legacy POST `/upload`, POST `/firmware`, POST `/api/calibrate` and DELETE log
routes are **not available**. The default AP is open, and read-only telemetry
and closed logs are visible to connected clients. Do not expose the device to an
untrusted network. Browser firmware updates must remain unavailable until signed
images, flash slots, MCUboot rollback and recovery are independently qualified.
The prior SD dashboard asset remains in Git for host-side use; it is not served
by this firmware.

With `configs/maintenance.conf` enabled, use the physical UART console:
`gdl status`, `gdl stop` (drain, sync, close, unmount; wait for successful ACK),
`gdl start` (request a new recording), `gdl calibrate` (power only, zero current).
To download the most recent closed log, stop and start a new session, wait for
SD ready, then refresh the log list. Stop again before physical card removal.
