# Reliability hardening — integrated qualification candidate

Branch: `feature/reliability-hal-backport`; based on `feature/reliability-hardening` (`05f4627bef823990cefa7c26227eb339e34dfaf7`).
Scope: shared power, motion and combined services. This is not a release.
Includes a scoped, version-controlled upstream Espressif HAL ROM libc backport
(`patches/hal_espressif/esp32s2-rom-locale-backport.patch`, upstream commit
`b4dbf5eaf77c781e8ac59a18a46702fbaef77f4e`) applied reproducibly to the pinned
`hal_espressif` base (`b7953b8019361d09e613f7011d2ccc41b984d087`). No Zephyr
core/driver patches, west manifest changes, SDK changes, or boot partition
changes are included. Prior sensor fixes (deferred LSM303 init, ADXL345 100 Hz,
75 Hz magnetometer with bounded retries) remain unchanged.

## Implemented and boundaries

- Preserve media on mount error; filesystem owns disk init/deinit. Remove raw
  disk probe/init/deinit. Serialize filesystem operations and guard file handles.
- Distinct numbered CSV sessions based on directory scan, no overwrite and no
  index-file dependency; detect short writes, attempt partial-row truncation,
  then close the session on write failure. Check sync and close results.
- Count written/synced, failed, uncommitted, drops, offline samples and queue
  high-water observations. Time-bounded sync policy (nominal 1 s) as well as
  per-profile count. No absolute guarantees on FAT/SD after power removal.
- Motion/combined 4 MHz SD SPI, sync count 50; power retains prior SPI and sync
  count 10. Same 75 Hz magnetometer configuration. These settings were measured
  previously on the motion profile, not on combined/power profiles.
- Motion priority 3, power 4, storage 5; MQTT/UART/AP manager 6. Native HTTP
  scheduled preemptibly by Zephyr. Optional service failure does not block
  acquisition; storage startup wait bounded at two seconds. Offline admission
  is counted. Power uses absolute-period scheduling; calibration can interrupt it.
- Shared recording maintenance (`storage_sink.h`) for both UART (`gdl stop`,
  `gdl start`, `gdl rotate`, `gdl status`) and local Web REST API
  (`POST /api/recording/{stop,start,rotate}`): drain/sync/close/unmount on stop,
  rotate to next file without unmounting, and explicit active filenames + SD
  free space in status. No successful ACK when timeout or close/unmount fails.
- Native HTTP/1, embedded dashboard with single-glance status bar, sensor
  badges, protected closed log access, resource limits, IPv4-only AP/DHCP
  (`CONFIG_NET_IPV6=n`), and MQTT loss accounting. Web download streaming is
  still synchronous in the native server thread; simultaneous service needs
  qualification. Destructive file deletion and OTA remain disabled.
- Optional native task watchdog diagnostics (sampler progress only, no hardware
  watchdog or automatic reset) and Thread Analyzer configuration. Serial status
  uses coherent snapshots. No new high-rate UART motion stream in this candidate.
- **OTA is not implemented or qualified.** Unsafe HTTP upload removed, no early
  automatic image confirmation. Existing application boot configuration retained;
  actual bootloader and flash layout not changed. Do not activate an unconfirmed
  trial image or modify the bootloader until rollback and USB recovery are proven.
  MCUmgr transport/signing/authentication, health-gated confirmation and rollback
  remain open requirements. The old custom browser asset/upload/delete and
  browser-calibration functionality are intentionally not carried into this build.
  Power calibration is available locally, closed-log downloads remain available.
- Native ADXL345 polling lacks a bounded wait on missing data-ready; progress
  diagnostics can detect this but cannot guarantee recovery. No driver patch.

## Build and test in pinned workspace

Use Zephyr v4.4.0 and the existing workspace manifest. First build the integrated
motion candidate (no flashing in the build script):

```
INTEGRATED_ONLY=1 ./scripts/check-reliability-builds.sh
```

Build logs, generated `.config`, devicetree, linker `.map`, ELF regression
reports (`*.rom-libc.json`), SHA-256 digests, memory summary, and West/HAL
provenance go to `build/reliability-validation`. Run without `INTEGRATED_ONLY`
for the full target matrix, including the non-debug integrated motion variant
(`motion-full-nodebug`), power, combined, no-SD, and opt-in diagnostics. If a
target build fails, stop before flashing and collect the corresponding `.log`.

### ESP32-S2 HAL ROM libc backport and ELF regression gate

Pinned Zephyr `v4.4.0` (`hal_espressif` `b7953b8019361d09e613f7011d2ccc41b984d087`)
strongly binds 18 locale-dependent ctype/case-conversion symbols (including
`strcasecmp` and `strncasecmp`) to ESP32-S2 ROM addresses. Under Zephyr SDK
`1.0.1` Picolibc, calling these ROM bindings faults (`EXCCAUSE 28`, `VADDR=0`)
when ROM accesses uninitialized ROM libc locale state.

- `./scripts/init-workspace.sh`, `./scripts/build.sh`, and
  `./scripts/check-reliability-builds.sh` automatically invoke
  `python3 scripts/prepare-hal-espressif.py --apply --board <board>` on
  `esp32s2*` targets. The helper is idempotent and fails closed on wrong HAL
  base commit, partial/corrupt patches, unexpected tracked edits, or untracked
  collisions in `components/esp_rom/esp32s2/ld/`.
- Users invoking `west build` directly (or running `west update` later) must
  run `python3 scripts/prepare-hal-espressif.py --apply` first. See
  [patches/hal_espressif/README.md](../patches/hal_espressif/README.md) for
  exact upstream provenance, SHA-256 digests, and removal criteria.
- Every ESP32-S2 build via `./scripts/build.sh` and every flash via
  `./scripts/flash.sh` runs `python3 scripts/check-rom-libc.py <build_dir>`.
  The gate rejects any `ABS`/ROM binding for the 18 symbols, requires an
  executable selected-libc `strcasecmp` definition and non-ROM HTTP call target
  on web-enabled images, and invokes `west flash --no-rebuild` after printing
  the artifact SHA-256 digests so a stale or ungated binary cannot be flashed.

Integrated web qualification includes native HTTP debug logging and UART net
shell. Motion/combined additionally enable I2C shell. The web fragment reserves
separate eventfds for native HTTP and the DHCP/socket service, sizes poll and
TCP context budgets, and uses explicit IPv4 binding. The target gate checks
generated values. See [Web UI](web-ui.md) for actual listener evidence and
correct AP address. These changes address a source-verified resource
allocation hazard, not a hardware-confirmed root cause. Re-run timing and
memory qualification without verbose debug logging after functional tests.

After a successful motion build, with the actual USB device verified:

```
BUILD_DIR=build/reliability-validation/motion-full ESP_DEVICE=/dev/ttyACM0 ./scripts/flash.sh
```

First use a backed-up spare SD card and no powered motor/ESC. Cold boot; capture
serial log, verify mount before acquisition or bounded degraded startup, 50 Hz,
no steady-state missed deadlines, SD counters, and all sensor validity. Use
`gdl status`, `gdl stop` and `gdl start`; check the stopped state and clean
shutdown ACK before physical removal. Test web from the AP, including with no
SD card, and compare closed download hashes with host reads. Keep the preceding
known-good firmware and USB recovery path available. Power/combined flash must
wait for correct wiring and bootloader/partition compatibility checks; no erase
or bootloader migration is part of this candidate.

## Qualification matrix (not executed on target here)

| Gate | Procedure / acceptance |
|---|---|
| Target build | Integrated motion then complete matrix, no Kconfig warnings or link errors; inspect RAM/flash/map |
| Recording | Each profile 30 min; motion 49–51 Hz, p99 interval <=25 ms, steady misses/drops/write errors 0; physical value checks |
| Startup | 20 cold and 20 warm resets on disposable media; preserve all closed files; report startup/offline gaps separately |
| SD failure | No card, full/invalid card, failed mount; no format or overwrite; telemetry still available |
| Stop/restart | Successful drain/sync/close/unmount ACK; new unique file after restart; fail-closed on timeout |
| File integrity | Parse actual CSVs, compare headers/columns, timestamps, sequence gaps, units, data hashes; test partial write and interrupted power only on expendable media |
| HTTP | 1000 sequential GETs, at least two clients, slow/aborted download, concurrent status polling; closed file hash identical, active file conflict; unauthorized write routes rejected |
| AP/MQTT | AP reconnect, broker unavailable/restarted, actual received messages; report QoS 0 limitations; no sampling dependency |
| Diagnostics | Check stack margin and heap, test progress monitoring only; no automatic-reset claim |
| OTA | BLOCKED: get actual bootloader config, signed artifact size/slot fit, supported revert mode, key handling, USB recovery and interruption/rollback tests |
| Long run | 8 h integrated on disposable media after preceding gates pass |

Reference implementation APIs (pinned):
- Zephyr v4.4.0 `include/zephyr/net/http/service.h`, `server.h`, upstream HTTP sample and `subsys/net/lib/http/http_server_http1.c` / `http_server_core.c`.
- Zephyr v4.4.0 `subsys/fs/fat_fs.c`, `subsys/fs/fs.c`, `include/zephyr/fs/fs.h`, and Disk Access API.
- Zephyr v4.4.0 `include/zephyr/net/wifi_mgmt.h`, DHCPv4 server, MQTT TCP transport and native socket timeout implementation.
- Zephyr v4.4.0 `share/sysbuild/images/bootloader/Kconfig` (overwrite-only explicitly cannot revert), Task Watchdog API and implementation.
- FatFS application note: https://elm-chan.org/fsw/ff/doc/appnote.html
- MCUboot design: https://docs.mcuboot.com/design.html

Host tests exercise the production math and formatting, build argument routing
using a stub west, and real storage FS wrapper against a mock filesystem. They
are not a substitute for target linking, runtime FatFS, or physical power-loss
validation. See the separate delivery report for actual executed test evidence.

### Build gate and partial West workspaces

The application web feature depends on the explicitly enabled native HTTP server
and wildcard support. The web configuration fragment enables both. Do not
make the application select HTTP_SERVER while depending on NET_SOCKETS: the
native HTTP server already selects sockets, and the reverse dependency causes
a Kconfig cycle even before compilation.

The build gate records the resolved manifest and every West project's actual
checkout SHA (or UNCLONED) in `west-projects.tsv`, including inactive projects.
A full `west-manifest.yml` is produced only when all projects are cloned;
`west-provenance-status.txt` explicitly marks an incomplete manifest. No
network fetch is performed, no build failure is suppressed, and the target
build still requires its actual dependencies. A requested web profile fails
qualification if its generated configuration does not enable the web feature.

### Motion device binding contract

Zephyr v4.4.0's LIS2DH driver requires the `st,lis2dh` compatible in
devicetree, even for LSM303DLHC acceleration hardware. Use the same
`"st,lis2dh", "st,lsm303dlhc-accel"` list as upstream
`boards/st/stm32f3_disco/stm32f3_disco.dts`. Keep deferred initialization.
Motion configuration fragments explicitly request their native drivers, and
the sampler checks each selected driver's Kconfig symbol and compatible at
compile time. Integrated qualification also checks the expected generated
driver symbols. No native Zephyr driver modifications are required.
