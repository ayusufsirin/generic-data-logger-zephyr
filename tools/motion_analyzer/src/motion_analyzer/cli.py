"""Command-line entry point for CSV replay and live MQTT 3D EKF/damping analysis."""

from __future__ import annotations

import argparse
import collections
import datetime as dt
import json
import pathlib
import signal
import sys
import time
from typing import Deque, Optional

from .analysis.damping import (
    SlidingDampingTracker,
    analyze_session_damping,
    format_damping_report,
    metrics_to_json_dict,
)
from .filters.ekf import EkfConfig, ErrorStateQuaternionEKF
from .models import OrientationEstimate
from .readers import CsvMotionReader, MotionReader, MqttMotionReader


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="gdl-motion",
        description="3D EKF orientation, oscillation & mechanical damping analyzer (CSV & live MQTT)",
    )
    sub = parser.add_subparsers(dest="mode", required=True)

    def add_common(p: argparse.ArgumentParser) -> None:
        p.add_argument("--accel", choices=("mpu6050", "lsm303", "adxl345"), default="mpu6050", help="Primary accelerometer source for EKF")
        p.add_argument("--use-mag", action="store_true", help="Enable optional LSM303 magnetometer yaw correction (default: 6-DoF)")
        p.add_argument("--no-position", action="store_true", help="Disable 3D heave/sway/surge oscillation displacement path (rotate in place)")
        p.add_argument("--no-viewer", action="store_true", help="Headless mode: print/export damping report only without starting Rerun")
        p.add_argument("--web-port", type=int, default=9090, help="Rerun Web Viewer HTTP port")
        p.add_argument("--grpc-port", type=int, default=9876, help="Rerun gRPC data server port")
        p.add_argument("--public-host", default="localhost", help="Hostname shown in browser URL for Rerun Web Viewer")
        p.add_argument("--save-rrd", default=None, help="Optional path to save Rerun .rrd recording")
        p.add_argument("--report-json", default=None, help="Optional path to write damping summary JSON")
        p.add_argument("--window-s", type=float, default=15.0, help="Sliding window seconds for live damping metrics")
        p.add_argument("--memory-limit", default="128MiB", help="Rerun gRPC server memory limit (e.g. 128MiB, 256MiB)")
        p.add_argument("--no-raw-sensors", action="store_true", help="Skip logging raw 3-accelerometer series to further reduce browser RAM")

    p_csv = sub.add_parser("csv", help="Analyze and visualize a recorded motion_XXXX.csv file")
    p_csv.add_argument("path", help="Path to motion_XXXX.csv")
    p_csv.add_argument("--start-s", type=float, default=None, help="Start offset in seconds")
    p_csv.add_argument("--end-s", type=float, default=None, help="End offset in seconds")
    p_csv.add_argument("--max-samples", type=int, default=None, help="Limit number of rows read")
    p_csv.add_argument("--no-hold", action="store_true", help="Exit immediately after processing instead of keeping Web Viewer alive")
    add_common(p_csv)

    p_mqtt = sub.add_parser("mqtt", help="Stream live motion/sample JSON from MQTT broker with 3D EKF & scrubbing")
    p_mqtt.add_argument("--host", default="mosquitto", help="MQTT broker hostname/IP")
    p_mqtt.add_argument("--port", type=int, default=1883, help="MQTT broker port")
    p_mqtt.add_argument("--topic", default="motion/sample", help="MQTT topic")
    p_mqtt.add_argument("--record-csv", default=None, help="File path or directory (auto-timestamped live_YYYYMMDD_HHMMSS.csv) to mirror live MQTT stream")
    add_common(p_mqtt)

    return parser


def run_pipeline(
    reader: MotionReader,
    *,
    ekf_cfg: EkfConfig,
    use_viewer: bool,
    web_port: int,
    grpc_port: int,
    public_host: str,
    save_rrd: Optional[str],
    report_json: Optional[str],
    window_s: float,
    memory_limit: str,
    log_raw_sensors: bool,
    hold_after_eof: bool,
) -> int:
    ekf = ErrorStateQuaternionEKF(ekf_cfg)
    tracker = SlidingDampingTracker(window_s=window_s, update_interval_s=1.0)
    viewer = None

    if use_viewer:
        from .viewer import RerunMotionViewer

        viewer = RerunMotionViewer(
            serve_web=True,
            web_port=web_port,
            grpc_port=grpc_port,
            public_host=public_host,
            save_rrd=save_rrd,
            server_memory_limit=memory_limit,
            log_raw_sensors=log_raw_sensors,
        )
        viewer.start()
        print(f"[Rerun Web Viewer] Open in browser: {viewer.web_url}", flush=True)

    stop_requested = False

    def _handle_sig(signum, frame) -> None:
        nonlocal stop_requested
        stop_requested = True
        if isinstance(reader, MqttMotionReader):
            reader.stop()

    signal.signal(signal.SIGINT, _handle_sig)
    signal.signal(signal.SIGTERM, _handle_sig)

    # Bound in-memory history in live mode (~10 min at 50 Hz) so long runs stay flat in RAM
    estimates: list[OrientationEstimate] | Deque[OrientationEstimate] = (
        collections.deque(maxlen=30000) if reader.is_live else []
    )
    batch_samples = []
    batch_estimates: list[OrientationEstimate] = []
    batch_size = 10 if reader.is_live else 512
    sample_count = 0
    last_log = time.monotonic()

    print(f"[MotionAnalyzer] Reading from {reader.source_name} (accel={ekf_cfg.accel_source}, use_mag={ekf_cfg.use_mag})", flush=True)

    with reader:
        for sample in reader:
            if stop_requested:
                break
            sample_count += 1
            est = ekf.update(sample)
            if est is None:
                continue
            estimates.append(est)
            if viewer is not None:
                batch_samples.append(sample)
                batch_estimates.append(est)
                if len(batch_estimates) >= batch_size:
                    viewer.log_batch(batch_samples, batch_estimates)
                    batch_samples.clear()
                    batch_estimates.clear()
            snap = tracker.push(est)
            if snap is not None and viewer is not None:
                viewer.log_damping_snapshot(est.time_s, est.sequence, snap)

            if reader.is_live and (time.monotonic() - last_log) >= 5.0:
                last_log = time.monotonic()
                print(
                    f"[LIVE] samples={sample_count} roll={est.roll_deg:+.2f} deg pitch={est.pitch_deg:+.2f} deg yaw={est.yaw_deg:+.2f} deg",
                    flush=True,
                )

    if viewer is not None and batch_estimates:
        viewer.log_batch(batch_samples, batch_estimates)
        batch_samples.clear()
        batch_estimates.clear()

    if isinstance(reader, CsvMotionReader) and reader.skipped_rows:
        print(
            f"[WARN] Skipped {reader.skipped_rows} malformed/corrupt rows ({reader.nul_rows} NUL-corrupted lines).",
            file=sys.stderr,
            flush=True,
        )

    if not estimates:
        print("[WARN] No valid motion samples processed.", file=sys.stderr, flush=True)
        return 1

    metrics = analyze_session_damping(list(estimates))
    print("\n" + format_damping_report(metrics, source_name=reader.source_name), flush=True)

    if report_json:
        out_path = pathlib.Path(report_json)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "source": reader.source_name,
            "samples_processed": len(estimates),
            "metrics": metrics_to_json_dict(metrics),
        }
        out_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        print(f"[Report] Saved JSON summary to {out_path}", flush=True)

    if viewer is not None:
        viewer.log_summary_report(metrics, source_name=reader.source_name)
        if hold_after_eof and not stop_requested:
            print(f"[Rerun Web Viewer] Ready — browse {viewer.web_url} (Ctrl+C to exit)", flush=True)
            while not stop_requested:
                time.sleep(0.5)

    return 0


def main(argv: Optional[list[str]] = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)

    ekf_cfg = EkfConfig(accel_source=args.accel, use_mag=args.use_mag, enable_position=not args.no_position)

    if args.mode == "csv":
        reader: MotionReader = CsvMotionReader(
            args.path,
            start_s=args.start_s,
            end_s=args.end_s,
            max_samples=args.max_samples,
        )
        hold = not args.no_hold
    else:
        record_csv_path = args.record_csv
        if record_csv_path:
            p = pathlib.Path(record_csv_path)
            if p.suffix.lower() != ".csv":
                ts = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
                record_csv_path = str(p / f"live_{ts}.csv")
        reader = MqttMotionReader(
            host=args.host,
            port=args.port,
            topic=args.topic,
            record_csv=record_csv_path,
        )
        if record_csv_path:
            print(f"[Recorder] Mirroring live MQTT stream to {record_csv_path}", flush=True)
        hold = False

    return run_pipeline(
        reader,
        ekf_cfg=ekf_cfg,
        use_viewer=not args.no_viewer,
        web_port=args.web_port,
        grpc_port=args.grpc_port,
        public_host=args.public_host,
        save_rrd=args.save_rrd,
        report_json=args.report_json,
        window_s=args.window_s,
        memory_limit=args.memory_limit,
        log_raw_sensors=not args.no_raw_sensors,
        hold_after_eof=hold,
    )


if __name__ == "__main__":
    raise SystemExit(main())
