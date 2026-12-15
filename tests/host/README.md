# Baseline power regression checks

Run `./tests/host/run.sh` from the repository (host C compiler, Python 3, Bash).
The harness compiles the production power sampler, energy meter, current/voltage
conversion and number formatter using a small Zephyr API shim and controlled ADC
values. The shim pins the legacy default calibration and oversampling constants;
it is not a Zephyr emulator. The Python checks are static assertions about the
legacy CSV and MQTT topic, not actual SD writes or MQTT exchanges.

## Target build gate (inside the existing Zephyr Docker shell)

Run the following on this test-only commit (application tree identical to `99086ef`),
with the existing Zephyr v4.4.0 workspace initialized. Do not flash the old power
configuration on the new motion-only wiring. Use separate pristine directories.

```bash
./tests/host/run.sh
./scripts/check-baseline-builds.sh
```

The latter runs the fake-ADC default, existing real ADC with SD/UART/OTA and no
Wi-Fi, and the existing full helper build. It records tool versions, frozen west
manifest and build logs, and stops immediately on failure. Preserve `.config`,
`zephyr.dts` and the build logs under the selected validation output directory.
Real ADC/SD/Wi-Fi/OTA behavior still requires bench testing. Passing the host
checks alone is not a target build or hardware acceptance result.
