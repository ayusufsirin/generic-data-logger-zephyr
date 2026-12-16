"""Check build helper arguments with a fake west; no target build is implied."""
import os, subprocess, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as d:
    stub = Path(d) / 'west'
    stub.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
    stub.chmod(0o755)
    env = {**os.environ, 'PATH': d + ':' + os.environ['PATH']}
    for k in ('PROFILE','BOARD','BUILD_DIR','EXTRA_CONF_FILE','EXTRA_DTC_OVERLAY_FILE',
              'ENABLE_WIFI','ENABLE_SD','ENABLE_MQTT','ENABLE_WEB','MOTION_SENSORS','GDL_EXTRA_CONF_FILE'):
        env.pop(k, None)
    def build(**opts):
        return subprocess.check_output(['bash','scripts/build.sh'], cwd=root, env={**env,**opts},text=True)
    legacy = build()
    assert 'real_adc.conf' in legacy and 'ota.conf' in legacy and 'motion_only.conf' not in legacy
    allmotion = build(PROFILE='motion_logger')
    assert 'motion_only.conf' in allmotion and 'real_adc' not in allmotion and 'ota.conf' not in allmotion
    assert 'motion_sd.conf' in allmotion and 'mqtt_ap.conf' not in allmotion
    for sensor in ('mpu6050','lsm303dlhc','adxl345'):
        out = build(PROFILE='motion_logger',MOTION_SENSORS=sensor)
        assert sensor+'.overlay' in out and sensor+'.conf' in out
        for other in set(('mpu6050','lsm303dlhc','adxl345'))-{sensor}:
            assert other+'.overlay' not in out and other+'.conf' not in out
    mqtt = build(PROFILE='motion_logger',ENABLE_WIFI='1',ENABLE_SD='0',ENABLE_WEB='0')
    assert 'mqtt_ap.conf' in mqtt and 'esp32s2_no_sd.overlay' in mqtt and 'sd_csv.conf' not in mqtt
    web = build(PROFILE='motion_logger',ENABLE_WIFI='1',ENABLE_SD='0',ENABLE_MQTT='0')
    assert 'web_status.conf' in web and 'motion_web.conf' in web and 'mqtt_ap.conf' not in web
    diag = build(PROFILE='motion_logger', ENABLE_WIFI='1', ENABLE_WEB='1',
                 GDL_EXTRA_CONF_FILE='configs/web_diagnostics.conf;configs/motion_bus_diag.conf')
    assert 'configs/web_diagnostics.conf;configs/motion_bus_diag.conf' in diag
    assert 'web_diagnostics.conf' not in web and 'motion_bus_diag.conf' not in web
    combined = build(PROFILE='combined_logger',ENABLE_WIFI='1')
    assert 'real_adc.conf' in combined and 'motion_only.conf' not in combined and 'web_status.conf' in combined
    bad = subprocess.run(['bash','scripts/build.sh'],cwd=root,env={**env,'PROFILE':'motion_logger','ENABLE_MQTT':'1'},capture_output=True)
    assert bad.returncode != 0
print('PASS: build profile argument routing (stub west only)')
