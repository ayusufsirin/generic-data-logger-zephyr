"""Check build helper arguments and fail-closed HAL/ELF gates with a fake west."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
build_script = root / "scripts/build.sh"

with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    stub_west = tmp / "west"
    stub_west.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
    stub_west.chmod(0o755)

    prep_stub = tmp / "prep_stub.py"
    prep_stub.write_text(
        "import sys\n"
        "print('STUB_HAL_PREP ' + ' '.join(sys.argv[1:]))\n"
    )
    elf_stub = tmp / "elf_stub.py"
    elf_stub.write_text(
        "import sys\n"
        "print('STUB_ELF_GATE ' + ' '.join(sys.argv[1:]))\n"
    )

    base_env = {**os.environ, "PATH": str(tmp) + ":" + os.environ["PATH"]}
    for k in (
        "PROFILE", "BOARD", "BUILD_DIR", "EXTRA_CONF_FILE", "EXTRA_DTC_OVERLAY_FILE",
        "ENABLE_WIFI", "ENABLE_SD", "ENABLE_MQTT", "ENABLE_WEB", "MOTION_SENSORS",
        "GDL_EXTRA_CONF_FILE", "GDL_HAL_ESPRESSIF_DIR", "GDL_HAL_PREP_TOOL",
        "GDL_ROM_LIBC_TOOL",
    ):
        base_env.pop(k, None)

    # 1. Fail-closed check: real prepare-hal-espressif.py rejects missing HAL dir
    fail_hal = subprocess.run(
        ["bash", str(build_script)],
        cwd=tmp,
        env={**base_env, "GDL_HAL_ESPRESSIF_DIR": str(tmp / "missing_hal")},
        capture_output=True,
        text=True,
    )
    assert fail_hal.returncode != 0, "build.sh must fail closed when HAL dir is missing"
    assert "HAL directory not found" in fail_hal.stderr

    # 2. Fail-closed check: real check-rom-libc.py rejects missing ELF after build
    fail_elf = subprocess.run(
        ["bash", str(build_script)],
        cwd=tmp,
        env={**base_env, "GDL_HAL_PREP_TOOL": str(prep_stub)},
        capture_output=True,
        text=True,
    )
    assert fail_elf.returncode != 0, "build.sh must fail closed when ELF is missing"
    assert "Target ELF not found" in fail_elf.stderr

    # 3. Non-ESP32-S2 board passes real prepare-hal-espressif.py without override
    non_s2 = subprocess.run(
        ["bash", str(build_script)],
        cwd=tmp,
        env={
            **base_env,
            "BOARD": "esp32_devkitc",
            "GDL_HAL_ESPRESSIF_DIR": str(tmp / "missing_hal"),
        },
        capture_output=True,
        text=True,
    )
    assert non_s2.returncode == 0, f"non-ESP32-S2 build failed: {non_s2.stderr}"
    assert "esp32_devkitc" in non_s2.stdout

    # 4. Profile routing + ordering checks with injected recording stubs
    stub_env = {
        **base_env,
        "GDL_HAL_PREP_TOOL": str(prep_stub),
        "GDL_ROM_LIBC_TOOL": str(elf_stub),
    }

    def build(**opts):
        return subprocess.check_output(
            ["bash", str(build_script)], cwd=tmp, env={**stub_env, **opts}, text=True
        )

    legacy = build()
    assert "real_adc.conf" in legacy and "ota.conf" in legacy and "motion_only.conf" not in legacy
    assert legacy.index("STUB_HAL_PREP --apply --board esp32s2_lolin_mini") < legacy.index("build")
    assert legacy.index("build") < legacy.index("STUB_ELF_GATE build/esp32s2_lolin_mini")

    allmotion = build(PROFILE="motion_logger")
    assert "motion_only.conf" in allmotion and "real_adc" not in allmotion and "ota.conf" not in allmotion
    assert "motion_sd.conf" in allmotion and "mqtt_ap.conf" not in allmotion
    assert "STUB_ELF_GATE build/esp32s2_lolin_mini-motion_logger" in allmotion

    for sensor in ("mpu6050", "lsm303dlhc", "adxl345"):
        out = build(PROFILE="motion_logger", MOTION_SENSORS=sensor)
        assert sensor + ".overlay" in out and sensor + ".conf" in out
        for other in {"mpu6050", "lsm303dlhc", "adxl345"} - {sensor}:
            assert other + ".overlay" not in out and other + ".conf" not in out

    mqtt = build(PROFILE="motion_logger", ENABLE_WIFI="1", ENABLE_SD="0", ENABLE_WEB="0")
    assert "mqtt_ap.conf" in mqtt and "esp32s2_no_sd.overlay" in mqtt and "sd_csv.conf" not in mqtt

    web = build(PROFILE="motion_logger", ENABLE_WIFI="1", ENABLE_SD="0", ENABLE_MQTT="0")
    assert "web_status.conf" in web and "motion_web.conf" in web and "mqtt_ap.conf" not in web

    diag = build(
        PROFILE="motion_logger",
        ENABLE_WIFI="1",
        ENABLE_WEB="1",
        GDL_EXTRA_CONF_FILE="configs/web_diagnostics.conf;configs/motion_bus_diag.conf",
    )
    assert "configs/web_diagnostics.conf;configs/motion_bus_diag.conf" in diag
    assert "web_diagnostics.conf" not in web and "motion_bus_diag.conf" not in web

    combined = build(PROFILE="combined_logger", ENABLE_WIFI="1")
    assert "real_adc.conf" in combined and "motion_only.conf" not in combined and "web_status.conf" in combined

    bad = subprocess.run(
        ["bash", str(build_script)],
        cwd=tmp,
        env={**stub_env, "PROFILE": "motion_logger", "ENABLE_MQTT": "1"},
        capture_output=True,
    )
    assert bad.returncode != 0

    # 5. Flash script fail-closed and --no-rebuild verification
    flash_script = root / "scripts/flash.sh"
    flash_dir = tmp / "flash-build"
    (flash_dir / "zephyr").mkdir(parents=True)
    missing_flash = subprocess.run(
        ["bash", str(flash_script)],
        cwd=tmp,
        env={**base_env, "BUILD_DIR": str(flash_dir)},
        capture_output=True,
        text=True,
    )
    assert missing_flash.returncode != 0, "flash.sh must fail when ELF/BIN/.config missing"

    (flash_dir / "zephyr/zephyr.elf").write_bytes(b"\x7fELF")
    (flash_dir / "zephyr/zephyr.bin").write_bytes(b"BIN")
    (flash_dir / "zephyr/.config").write_text("CONFIG_SOC_SERIES_ESP32S2=y\n")
    ok_flash = subprocess.check_output(
        ["bash", str(flash_script)],
        cwd=tmp,
        env={
            **stub_env,
            "BUILD_DIR": str(flash_dir),
            "ESP_DEVICE": "/dev/ttyTEST0",
        },
        text=True,
    )
    assert f"STUB_ELF_GATE {flash_dir}" in ok_flash
    assert "--no-rebuild" in ok_flash and "/dev/ttyTEST0" in ok_flash

print("PASS: build/flash profile routing and fail-closed HAL/ELF gates (stub west only)")
