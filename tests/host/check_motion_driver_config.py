"""Verify app fragments and native driver matching contract (no target compilation)."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
expected = {
    "mpu6050": ("MPU6050",),
    "lsm303dlhc": ("LIS2DH", "LSM303DLHC_MAGN"),
    "adxl345": ("ADXL345",),
}
for sensor, drivers in expected.items():
    config = (root / f"app/configs/{sensor}.conf").read_text().splitlines()
    for driver in drivers:
        assert f"CONFIG_{driver}=y" in config, (sensor, driver)
    assert f"CONFIG_GDL_SENSOR_{sensor.upper()}=y" in config
overlay = (root / "app/overlays/lsm303dlhc.overlay").read_text()
accel = re.search(r"gdl_lsm_accel:\s*accelerometer@19\s*\{([^}]+)\}", overlay).group(1)
# Exact driver and chip compatible combination from upstream stm32f3_disco.
assert re.search(r'compatible\s*=\s*"st,lis2dh"\s*,\s*"st,lsm303dlhc-accel"\s*;', accel)
assert "zephyr,deferred-init;" in accel
assert "CONFIG_LIS2DH_ODR_5=y" in (root / "app/configs/lsm303dlhc.conf").read_text()
print("PASS: motion native driver config, LSM303 compatible and deferred-init contract")
