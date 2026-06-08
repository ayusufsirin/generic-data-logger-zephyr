#!/usr/bin/env python3
from __future__ import annotations

import argparse
import collections
import datetime as dt
import http.server
import json
import pathlib
import queue
import socket
import socketserver
import threading
import urllib.parse
from typing import Any


STATIC_DIR = pathlib.Path(__file__).resolve().parent / "static"


def utc_iso_now() -> str:
    return dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")


def encode_remaining_length(value: int) -> bytes:
    encoded = bytearray()
    while True:
        byte = value % 128
        value //= 128
        if value > 0:
            byte |= 0x80
        encoded.append(byte)
        if value == 0:
            break
    return bytes(encoded)


def decode_remaining_length(sock: socket.socket) -> int:
    multiplier = 1
    value = 0

    while True:
        byte = read_exact(sock, 1)[0]
        value += (byte & 0x7F) * multiplier
        if (byte & 0x80) == 0:
            return value
        multiplier *= 128
        if multiplier > 128 * 128 * 128:
            raise ValueError("malformed MQTT remaining length")


def read_exact(sock: socket.socket, length: int) -> bytes:
    data = bytearray()
    while len(data) < length:
        chunk = sock.recv(length - len(data))
        if not chunk:
            raise ConnectionError("socket closed")
        data.extend(chunk)
    return bytes(data)


def pack_utf8(text: str) -> bytes:
    encoded = text.encode("utf-8")
    return len(encoded).to_bytes(2, "big") + encoded


class DashboardState:
    def __init__(self, mqtt_bind: str, mqtt_port: int, http_bind: str, http_port: int) -> None:
        self._lock = threading.Lock()
        self._listeners: list[queue.Queue[dict[str, Any]]] = []
        self.samples: collections.deque[dict[str, Any]] = collections.deque(maxlen=200)
        self.status: dict[str, Any] = {
            "mqtt_bind": mqtt_bind,
            "mqtt_port": mqtt_port,
            "http_bind": http_bind,
            "http_port": http_port,
            "connected_clients": 0,
            "publish_count": 0,
            "last_client_id": None,
            "last_topic": None,
            "last_error": None,
            "last_sample_at": None,
            "started_at": utc_iso_now(),
        }

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return {
                "status": dict(self.status),
                "samples": list(self.samples),
            }

    def add_listener(self) -> queue.Queue[dict[str, Any]]:
        listener: queue.Queue[dict[str, Any]] = queue.Queue(maxsize=128)
        with self._lock:
            self._listeners.append(listener)
        return listener

    def remove_listener(self, listener: queue.Queue[dict[str, Any]]) -> None:
        with self._lock:
            if listener in self._listeners:
                self._listeners.remove(listener)

    def publish_event(self, event_type: str, payload: dict[str, Any]) -> None:
        event = {
            "type": event_type,
            "payload": payload,
        }
        with self._lock:
            listeners = list(self._listeners)

        for listener in listeners:
            try:
                listener.put_nowait(event)
            except queue.Full:
                try:
                    listener.get_nowait()
                except queue.Empty:
                    pass
                try:
                    listener.put_nowait(event)
                except queue.Full:
                    pass

    def update_status(self, **updates: Any) -> None:
        with self._lock:
            self.status.update(updates)
            snapshot = dict(self.status)
        self.publish_event("status", snapshot)

    def note_client_change(self, delta: int) -> None:
        with self._lock:
            self.status["connected_clients"] = max(0, self.status["connected_clients"] + delta)
            snapshot = dict(self.status)
        self.publish_event("status", snapshot)

    def record_publish(self, client_id: str | None, topic: str, payload_text: str) -> None:
        sample: dict[str, Any] = {
            "received_at": utc_iso_now(),
            "client_id": client_id,
            "topic": topic,
            "raw_payload": payload_text,
        }

        try:
            decoded = json.loads(payload_text)
        except json.JSONDecodeError:
            decoded = None

        if isinstance(decoded, dict):
            sample.update(decoded)

        with self._lock:
            self.samples.append(sample)
            self.status["publish_count"] += 1
            self.status["last_client_id"] = client_id
            self.status["last_topic"] = topic
            self.status["last_sample_at"] = sample["received_at"]
            self.status["last_error"] = None
            status_snapshot = dict(self.status)

        self.publish_event("sample", sample)
        self.publish_event("status", status_snapshot)


class MqttClientSession(threading.Thread):
    def __init__(self, broker: "MqttBroker", conn: socket.socket, address: tuple[str, int]) -> None:
        super().__init__(daemon=True)
        self.broker = broker
        self.conn = conn
        self.address = address
        self.client_id: str | None = None
        self.subscriptions: set[str] = set()
        self._send_lock = threading.Lock()

    def run(self) -> None:
        self.broker.state.note_client_change(1)
        try:
            self.handle_packets()
        except ConnectionError:
            pass
        except Exception as exc:
            self.broker.state.update_status(last_error=f"{type(exc).__name__}: {exc}")
        finally:
            self.broker.unregister_client(self)
            self.broker.state.note_client_change(-1)
            try:
                self.conn.close()
            except OSError:
                pass

    def handle_packets(self) -> None:
        self.conn.settimeout(30.0)
        while True:
            fixed_header = read_exact(self.conn, 1)[0]
            remaining_length = decode_remaining_length(self.conn)
            body = read_exact(self.conn, remaining_length)
            packet_type = fixed_header >> 4

            if packet_type == 1:
                self.handle_connect(body)
            elif packet_type == 3:
                self.handle_publish(fixed_header, body)
            elif packet_type == 8:
                self.handle_subscribe(body)
            elif packet_type == 12:
                self.send_packet(bytes([0xD0, 0x00]))
            elif packet_type == 14:
                return
            else:
                self.broker.state.update_status(
                    last_error=f"unsupported MQTT packet type {packet_type}"
                )
                return

    def handle_connect(self, body: bytes) -> None:
        if len(body) < 12:
            raise ValueError("short CONNECT packet")

        protocol_name_len = int.from_bytes(body[0:2], "big")
        pos = 2
        protocol_name = body[pos:pos + protocol_name_len].decode("utf-8", errors="replace")
        pos += protocol_name_len
        protocol_level = body[pos]
        pos += 1
        connect_flags = body[pos]
        pos += 1
        keepalive = int.from_bytes(body[pos:pos + 2], "big")
        pos += 2
        client_id_len = int.from_bytes(body[pos:pos + 2], "big")
        pos += 2
        self.client_id = body[pos:pos + client_id_len].decode("utf-8", errors="replace")

        if protocol_name != "MQTT" or protocol_level != 4:
            self.send_packet(b"\x20\x02\x00\x01")
            raise ValueError("unsupported MQTT protocol")

        if connect_flags & 0x01:
            self.send_packet(b"\x20\x02\x00\x02")
            raise ValueError("reserved CONNECT flag set")

        self.send_packet(b"\x20\x02\x00\x00")
        self.broker.state.update_status(
            last_client_id=self.client_id,
            last_error=None,
        )
        if keepalive > 0:
            self.conn.settimeout(float(max(keepalive * 2, 30)))

    def handle_subscribe(self, body: bytes) -> None:
        packet_id = body[0:2]
        pos = 2
        granted = bytearray()

        while pos < len(body):
            topic_len = int.from_bytes(body[pos:pos + 2], "big")
            pos += 2
            topic = body[pos:pos + topic_len].decode("utf-8", errors="replace")
            pos += topic_len
            if pos >= len(body):
                break
            requested_qos = body[pos]
            pos += 1
            if requested_qos <= 2:
                self.subscriptions.add(topic)
                granted.append(0x00)
            else:
                granted.append(0x80)

        payload = packet_id + bytes(granted)
        self.send_packet(bytes([0x90]) + encode_remaining_length(len(payload)) + payload)

    def handle_publish(self, fixed_header: int, body: bytes) -> None:
        qos = (fixed_header >> 1) & 0x03
        pos = 0
        topic_len = int.from_bytes(body[pos:pos + 2], "big")
        pos += 2
        topic = body[pos:pos + topic_len].decode("utf-8", errors="replace")
        pos += topic_len

        packet_id: bytes | None = None
        if qos > 0:
            packet_id = body[pos:pos + 2]
            pos += 2

        payload = body[pos:]
        payload_text = payload.decode("utf-8", errors="replace")

        self.broker.state.record_publish(self.client_id, topic, payload_text)
        self.broker.forward_publish(topic, payload)

        if qos == 1 and packet_id is not None:
            self.send_packet(b"\x40\x02" + packet_id)

    def send_publish(self, topic: str, payload: bytes) -> None:
        variable = pack_utf8(topic) + payload
        packet = bytes([0x30]) + encode_remaining_length(len(variable)) + variable
        self.send_packet(packet)

    def send_packet(self, packet: bytes) -> None:
        with self._send_lock:
            self.conn.sendall(packet)


class MqttBroker:
    def __init__(self, state: DashboardState, bind: str, port: int) -> None:
        self.state = state
        self.bind = bind
        self.port = port
        self._socket: socket.socket | None = None
        self._clients: set[MqttClientSession] = set()
        self._lock = threading.Lock()

    def start(self) -> None:
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind((self.bind, self.port))
        listener.listen()
        self._socket = listener

        thread = threading.Thread(target=self.accept_loop, daemon=True)
        thread.start()

    def accept_loop(self) -> None:
        assert self._socket is not None
        while True:
            conn, addr = self._socket.accept()
            session = MqttClientSession(self, conn, addr)
            with self._lock:
                self._clients.add(session)
            session.start()

    def unregister_client(self, client: MqttClientSession) -> None:
        with self._lock:
            self._clients.discard(client)

    def forward_publish(self, topic: str, payload: bytes) -> None:
        with self._lock:
            subscribers = [client for client in self._clients if topic in client.subscriptions]

        for client in subscribers:
            try:
                client.send_publish(topic, payload)
            except OSError:
                pass


class ThreadingHttpServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


class DashboardRequestHandler(http.server.BaseHTTPRequestHandler):
    server_version = "PowerDashboard/0.1"

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == "/":
            self.serve_file(STATIC_DIR / "index.html", "text/html; charset=utf-8")
            return
        if parsed.path == "/api/state":
            self.serve_json(self.server.app_state.snapshot())
            return
        if parsed.path == "/events":
            self.serve_events()
            return
        self.send_error(404, "Not found")

    def log_message(self, format: str, *args: Any) -> None:
        return

    def serve_file(self, path: pathlib.Path, content_type: str) -> None:
        data = path.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def serve_json(self, payload: dict[str, Any]) -> None:
        data = json.dumps(payload).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def serve_events(self) -> None:
        listener = self.server.app_state.add_listener()
        initial = {
            "type": "snapshot",
            "payload": self.server.app_state.snapshot(),
        }

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.end_headers()

        try:
            self.write_event(initial)
            while True:
                try:
                    event = listener.get(timeout=10.0)
                except queue.Empty:
                    self.wfile.write(b": keepalive\n\n")
                    self.wfile.flush()
                    continue

                self.write_event(event)
        except (BrokenPipeError, ConnectionResetError):
            pass
        finally:
            self.server.app_state.remove_listener(listener)

    def write_event(self, event: dict[str, Any]) -> None:
        event_type = event["type"]
        payload = json.dumps(event["payload"])
        self.wfile.write(f"event: {event_type}\n".encode("utf-8"))
        self.wfile.write(f"data: {payload}\n\n".encode("utf-8"))
        self.wfile.flush()


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Host-side MQTT broker and dashboard for Generic Data Logger samples"
    )
    parser.add_argument("--http-bind", default="127.0.0.1", help="HTTP bind address")
    parser.add_argument("--http-port", type=int, default=8080, help="HTTP port")
    parser.add_argument("--mqtt-bind", default="0.0.0.0", help="MQTT broker bind address")
    parser.add_argument("--mqtt-port", type=int, default=1883, help="MQTT broker port")
    return parser


def main() -> None:
    args = build_arg_parser().parse_args()

    state = DashboardState(args.mqtt_bind, args.mqtt_port, args.http_bind, args.http_port)
    broker = MqttBroker(state, args.mqtt_bind, args.mqtt_port)
    broker.start()

    httpd = ThreadingHttpServer((args.http_bind, args.http_port), DashboardRequestHandler)
    httpd.app_state = state  # type: ignore[attr-defined]

    print(f"MQTT broker listening on {args.mqtt_bind}:{args.mqtt_port}")
    print(f"HTTP dashboard available at http://{args.http_bind}:{args.http_port}")
    print("Press Ctrl+C to stop.")

    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()


if __name__ == "__main__":
    main()
