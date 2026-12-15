"""Static checks for the legacy wire contract; not runtime sink tests."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]

def read(path):
    return (root / path).read_text()

storage = read('app/src/sinks/storage_sink_sd_csv.c')
header = 'time_ms,voltage_v,current_a,power_w,mah,wh,raw_current_mv,raw_voltage_mv'
assert header + r'\n' in storage, 'Legacy CSV header changed'
assert re.search(r'"%llu,%s,%s,%s,%s,%s,%ld,%ld\\n"', storage), 'Legacy CSV row format changed'
assert '/SD:/log_%04d.csv' in storage, 'Legacy filename changed'
assert 'CONFIG_POWER_LOGGER_MQTT_TOPIC="power/sample"' in read('app/configs/mqtt_ap.conf')
print('PASS: static legacy CSV header/row/filename and MQTT topic contract')
