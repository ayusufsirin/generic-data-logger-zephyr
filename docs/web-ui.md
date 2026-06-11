# Web UI and Device Management

This document describes the HTTP features exposed by the firmware when
`configs/web_status.conf` is enabled.

The web server runs on the ESP32 access point side and normally listens at:

- dashboard: `http://192.168.4.1/`
- live status JSON: `http://192.168.4.1/status.json`

If the SD card contains `/www/index.html`, that file is served as the main
dashboard page. If it is missing, the firmware serves a smaller built-in page
with file-upload and OTA controls.

## Main Features

The current dashboard and HTTP API support:

- live sample status via `/status.json`
- serving static dashboard assets from `/SD:/www`
- uploading replacement dashboard or asset files to `/SD:/www`
- uploading a new OTA firmware image and rebooting into it
- listing, downloading, and deleting SD CSV log files
- requesting current-sensor zero calibration from the browser

## Dashboard File Uploads

The file upload action stores files inside the configured web root:

- default SD web root: `/SD:/www`
- upload endpoint with explicit file name: `POST /upload/<filename>`
- upload endpoint with implicit default name: `POST /upload`

The `/upload` form without a path writes `index.html`.

Typical use:

1. Open the AP dashboard in a browser.
2. Choose an updated `index.html` or other asset file intended for `/SD:/www`.
3. Upload the file.
4. Reload the page.

Notes:

- uploads require `CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS=y`
- the firmware creates the web-root directory if it does not already exist
- while uploads are running, sample sinks are temporarily suspended to reduce
  SD and flash contention

## OTA Firmware Update

The firmware update action accepts a raw Zephyr application image over HTTP:

- endpoint: `POST /firmware`
- alias: `POST /api/firmware`

The current helper build includes OTA support through `configs/ota.conf`, which
enables:

- `CONFIG_BOOTLOADER_MCUBOOT=y`
- `CONFIG_IMG_MANAGER=y`

OTA flow:

1. Build a firmware image with MCUboot support enabled.
2. Open the dashboard on the ESP32 AP.
3. Select the new firmware `.bin`.
4. Upload it through the firmware update control.
5. Wait for the device to reboot.

Current behavior:

- the image is written through Zephyr's image manager
- on success, the firmware requests a test upgrade with MCUboot
- the board immediately performs a cold reboot
- after boot, the application confirms the image so it becomes permanent

Practical cautions:

- use a firmware image built for the same board target
- do not power-cycle the board during upload
- expect the browser connection to drop during reboot

## Log Management

The web UI exposes SD-card CSV logs over HTTP.

Available operations:

- list logs: `GET /api/logs`
- download one log: `GET /logs/<filename>`
- delete one log: `DELETE /api/logs/<filename>`

Current implementation details:

- only files matching `log_*.csv` in `/SD:/` appear in the log list
- downloads stream the file directly from the SD card
- delete requests remove the file immediately

Typical use:

1. Open the dashboard.
2. Refresh or view the log list.
3. Click a log filename to download/open it.
4. Use the delete button only after confirming the file is no longer needed.

Notes:

- the CSV sink also maintains `/SD:/log_index.txt`, but that file is not shown
  in the web log list
- if the SD card is missing or not mounted, the log API returns no useful data

## Zero Calibration

The dashboard can trigger a new current zero-calibration cycle:

- endpoint: `POST /api/calibrate`

Current behavior:

- the sampler pauses long enough to recalibrate current zero
- the energy accumulator is reset afterward

During calibration:

- keep the motor and ESC idle
- keep load current at `0 A`

If current is flowing during calibration, later readings will be biased.

## Useful Paths

- `/` serves the dashboard from SD when available
- `/status.json` returns the latest sampled values
- `/api/status` is an alias for `/status.json`
- captive-portal probe URLs redirect to `/`
