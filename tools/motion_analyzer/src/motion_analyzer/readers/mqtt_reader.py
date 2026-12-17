"""MQTT adapter subscribing to live motion/sample JSON messages."""

from __future__ import annotations

import json
import pathlib
import queue
import threading
from typing import Iterator, Optional, TextIO

import paho.mqtt.client as mqtt

from ..models import MOTION_CSV_HEADER, MotionSample, SensorReading
from .base import MotionReader


def _parse_json_group(payload: dict, key: str) -> SensorReading:
    entry = payload.get(key)
    if not isinstance(entry, dict) or not entry.get("valid"):
        return SensorReading(valid=False)
    xyz = entry.get("xyz")
    t_ms = entry.get("time_ms")
    if not isinstance(xyz, list) or len(xyz) != 3 or t_ms is None:
        return SensorReading(valid=False)
    return SensorReading(
        valid=True,
        time_ms=int(t_ms),
        xyz=(float(xyz[0]), float(xyz[1]), float(xyz[2])),
    )


def parse_mqtt_payload(payload: str | bytes) -> MotionSample:
    """Parse one firmware motion/sample JSON payload into a canonical MotionSample."""
    text = payload.decode("utf-8", errors="strict") if isinstance(payload, bytes) else payload
    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError("MQTT payload must be a JSON object")
    if "time_ms" not in data or "sequence" not in data:
        raise ValueError("MQTT payload missing time_ms or sequence")
    return MotionSample(
        time_ms=int(data["time_ms"]),
        sequence=int(data["sequence"]),
        enabled_mask=int(data.get("enabled_mask", 0)),
        valid_mask=int(data.get("valid_mask", 0)),
        mpu_accel=_parse_json_group(data, "mpu6050_accel"),
        mpu_gyro=_parse_json_group(data, "mpu6050_gyro"),
        lsm_accel=_parse_json_group(data, "lsm303dlhc_accel"),
        lsm_mag=_parse_json_group(data, "lsm303dlhc_mag"),
        adxl_accel=_parse_json_group(data, "adxl345_accel"),
    )


class MqttMotionReader(MotionReader):
    """Subscribes to an MQTT broker and yields canonical MotionSample records.

    Optionally mirrors every live sample into a firmware-compatible CSV file so
    the exact same session can be re-analyzed or archived offline.
    """

    def __init__(
        self,
        host: str = "mosquitto",
        port: int = 1883,
        topic: str = "motion/sample",
        *,
        record_csv: Optional[str | pathlib.Path] = None,
        queue_size: int = 2048,
        poll_timeout_s: float = 0.25,
    ) -> None:
        self._host = host
        self._port = port
        self._topic = topic
        self._record_csv_path = pathlib.Path(record_csv) if record_csv else None
        self._poll_timeout_s = poll_timeout_s
        self._queue: queue.Queue[MotionSample] = queue.Queue(maxsize=queue_size)
        self._stop_event = threading.Event()
        self._client: Optional[mqtt.Client] = None
        self._csv_file: Optional[TextIO] = None
        self.messages_received: int = 0
        self.parse_errors: int = 0
        self.dropped_messages: int = 0
        self.connected: bool = False

    @property
    def source_name(self) -> str:
        return f"mqtt://{self._host}:{self._port}/{self._topic}"

    @property
    def is_live(self) -> bool:
        return True

    def _on_connect(self, client, userdata, flags, reason_code, properties=None) -> None:
        if reason_code == 0:
            self.connected = True
            client.subscribe(self._topic, qos=0)
        else:
            self.connected = False

    def _on_disconnect(self, client, userdata, disconnect_flags, reason_code, properties=None) -> None:
        self.connected = False

    def _on_message(self, client, userdata, msg) -> None:
        try:
            sample = parse_mqtt_payload(msg.payload)
        except (ValueError, KeyError, TypeError, UnicodeDecodeError):
            self.parse_errors += 1
            return

        self.messages_received += 1
        if self._csv_file is not None:
            self._csv_file.write(sample.to_csv_row() + "\n")
            if self.messages_received % 25 == 0:
                self._csv_file.flush()

        try:
            self._queue.put_nowait(sample)
        except queue.Full:
            self.dropped_messages += 1
            try:
                self._queue.get_nowait()
                self._queue.put_nowait(sample)
            except queue.Empty:
                pass

    def stop(self) -> None:
        self._stop_event.set()

    def close(self) -> None:
        self._stop_event.set()
        if self._client is not None:
            try:
                self._client.loop_stop()
                self._client.disconnect()
            except Exception:
                pass
            self._client = None
        if self._csv_file is not None:
            try:
                self._csv_file.flush()
                self._csv_file.close()
            except Exception:
                pass
            self._csv_file = None

    def __iter__(self) -> Iterator[MotionSample]:
        if self._record_csv_path is not None:
            self._record_csv_path.parent.mkdir(parents=True, exist_ok=True)
            self._csv_file = self._record_csv_path.open("w", encoding="utf-8", newline="\n")
            self._csv_file.write(MOTION_CSV_HEADER + "\n")
            self._csv_file.flush()

        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        client.on_connect = self._on_connect
        client.on_disconnect = self._on_disconnect
        client.on_message = self._on_message
        client.reconnect_delay_set(min_delay=1, max_delay=5)
        client.connect_async(self._host, self._port, keepalive=30)
        client.loop_start()
        self._client = client

        try:
            while not self._stop_event.is_set():
                try:
                    yield self._queue.get(timeout=self._poll_timeout_s)
                except queue.Empty:
                    continue
        finally:
            self.close()
