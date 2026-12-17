# Embedded dashboard — reliability candidate

The ESP32 AP exposes Zephyr v4.4.0's native HTTP/1 server on port 80. Connect to
`Generic-Data-Logger` and open `http://192.168.4.1/`. The dashboard is embedded
in firmware and does not require an SD card or `/www/index.html`.

The AP address is `192.168.4.1`; `192.168.4.11` is the first DHCP
client address, not the server address. The native service explicitly binds
IPv4 wildcard (`0.0.0.0:80`); the application logs a start *request*, not
listener readiness. The intended interface is the local AP. Do not connect
the unprotected read-only service to an untrusted network.

### Native HTTP resource allocation (Zephyr v4.4.0)

DHCP uses Zephyr's socket-service dispatcher, which reserves an eventfd.
The native HTTP server independently allocates a stop eventfd. The default
eventfd pool can be one without WPA supplicant, so enabling both services
without sizing the pool can prevent the HTTP listener from being created.
HTTP polls one stop event, a listener, and two client slots (four entries).
The default poll capacity can be three. The web fragment sets:

| Option | Value | Reason |
|---|---:|---|
| ZVFS_EVENTFD_MAX | 4 | Two required eventfds plus two spare |
| ZVFS_POLL_MAX | 8 | Four HTTP descriptors plus margin for service dispatcher |
| NET_MAX_CONTEXTS | 12 | Six nominal live contexts plus pending/teardown/reconnect headroom |
| NET_MAX_CONN | 16 | Connection registration headroom |
| NET_HTTP_SERVER_LOG_LEVEL | 3 | Failures and retries stay visible |

The HTTP server's initialization code logs successful bind/listen at debug
level. The integrated qualification build includes `configs/web_diagnostics.conf`
to enable this log, local UART `net http` (registered services/resources),
`net iface` and `net conn`. Motion qualification also adds
`configs/motion_bus_diag.conf` for the UART I2C shell. These fragments are
bench-only; diagnostic logging can affect scheduling. No Zephyr source change
is involved. The resource budget is verified against generated Kconfig by
`scripts/check-web-config.py` and guarded by compile-time assertions. The
old target's eventfd/poll allocation was not captured; the exhaustion
mechanism is verified from upstream source, not yet measured on this board.

Expect `Initialized HTTP Service 0.0.0.0:80` from `net_http_server` on the
diagnostic build. This is distinct from the earlier application start request.
On ESP32-S2 with Zephyr `v4.4.0` / SDK `1.0.1` Picolibc, ensure the build
passed `scripts/check-rom-libc.py` (automatic in `./scripts/build.sh` and
revalidated before `west flash --no-rebuild` in `./scripts/flash.sh`) so
`on_header_field` resolves `strcasecmp` from Picolibc rather than ESP32-S2 ROM.
Then open `http://192.168.4.1/api/health` and the dashboard; verify closed-log
download, active-file protection, and acquisition counters under load.

### Endpoints

| Method | Resource | Behavior |
|---|---|---|
| GET | `/`, `/index.html` | Embedded dashboard (single-glance status bar, sensor badges, recording controls) |
| GET | `/api/status`, `/status.json` | Latest power measurement, if enabled |
| GET | `/api/motion` | Latest motion measurement, if enabled |
| GET | `/api/health` | SD state/active filenames/free space, SD/MQTT counters, watchdog flags |
| GET | `/api/logs` | Closed root CSV files only, if SD available |
| GET | `/logs/<filename>` | Closed log, exact length streamed, no active writers |
| POST | `/api/recording/rotate` | Drain, sync, close current CSV and immediately open next session (keeps SD mounted) |
| POST | `/api/recording/stop` | Drain, sync, close and unmount SD safely (409 if download open or busy) |
| POST | `/api/recording/start` | Mount SD and open next CSV session after stop (409 if already running) |

SD unavailable: log operations return an error, live telemetry remains available.
An active filename returns conflict, not a second handle. URLs are restricted to
`log_NNNN.csv` and `motion_NNNN.csv` (4–10 digits). Closed log downloads are
bounded by a 120 s application deadline and 3 s socket send timeout; directory
listing by 10 s. Native HTTP currently has two client slots, a 10 s inactivity
limit and a single server thread; these limits do not guarantee concurrent long
transfers. HTTP is experimental in this Zephyr version and needs target testing.

Legacy POST `/upload`, POST `/firmware`, POST `/api/calibrate` and DELETE log
routes remain **unavailable**. By user decision (local boat AP), recording
`start`/`stop`/`rotate` endpoints are enabled on the local AP with browser
confirmation; destructive file deletion and browser firmware updates remain
disabled. Do not expose the device to an untrusted network. IPv6 is explicitly
disabled (`CONFIG_NET_IPV6=n`) on IPv4-only AP profiles to avoid unused stack
overhead and reclaim SRAM.
The prior SD dashboard asset remains in Git for host-side use; it is not served
by this firmware.

With `configs/maintenance.conf` enabled, the UART console exposes the exact
same underlying `storage_sink` control API:
`gdl status`, `gdl rotate` (close current CSV and open next file),
`gdl stop` (drain, sync, close, unmount; wait for successful ACK),
`gdl start` (start a new recording), `gdl calibrate` (power only, zero current).
To download the most recent session without cycling power, use **Yeni Oturum
(Rotate)** in the dashboard (or `gdl rotate` on UART); stop (`gdl stop` or
**Kaydı Durdur**) and wait for ACK before physical card removal.
