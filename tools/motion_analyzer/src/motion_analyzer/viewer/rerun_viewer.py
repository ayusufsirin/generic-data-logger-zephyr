"""Rerun 3D + 2D time-series & damping visualization sink."""

from __future__ import annotations

from collections import deque
from typing import Deque, Dict, Optional

import numpy as np

from ..analysis.damping import format_damping_report
from ..filters.ekf import quat_to_rotmat
from ..models import AxisDampingMetrics, MotionSample, OrientationEstimate


def _import_rerun():
    import rerun as rr

    return rr


class RerunMotionViewer:
    """Streams 3D hull/platform orientation, vectors, raw sensors, and damping metrics to Rerun.

    Works identically for offline CSV replay and live MQTT streaming — Rerun's
    built-in timeline supports full forward/backward scrubbing in both modes.
    """

    def __init__(
        self,
        app_id: str = "generic-data-logger-motion",
        *,
        serve_web: bool = True,
        web_port: int = 9090,
        grpc_port: int = 9876,
        public_host: str = "localhost",
        save_rrd: Optional[str] = None,
        trail_length: int = 150,
    ) -> None:
        self._rr = _import_rerun()
        self._app_id = app_id
        self._serve_web = serve_web
        self._web_port = web_port
        self._grpc_port = grpc_port
        self._public_host = public_host
        self._save_rrd = save_rrd
        self._trail: Deque[list[float]] = deque(maxlen=trail_length)
        self._t0_s: Optional[float] = None
        self._server_uri: Optional[str] = None

    @property
    def web_url(self) -> Optional[str]:
        if not self._serve_web:
            return None
        return f"http://{self._public_host}:{self._web_port}/?url=rerun%2Bhttp%3A%2F%2F{self._public_host}%3A{self._grpc_port}%2Fproxy"

    def _build_default_blueprint(self):
        rr = self._rr
        try:
            import rerun.blueprint as rrb

            return rrb.Blueprint(
                rrb.Horizontal(
                    rrb.Spatial3DView(origin="world", name="3D Oscillation & Hull"),
                    rrb.Vertical(
                        rrb.TimeSeriesView(origin="orientation", name="Roll / Pitch / Yaw (deg)"),
                        rrb.TimeSeriesView(origin="angular_rate", name="Angular Rate omega (rad/s)"),
                        rrb.Horizontal(
                            rrb.TimeSeriesView(origin="damping", name="Live Damping Metrics"),
                            rrb.TextDocumentView(origin="report", name="Mechanical Damping Report"),
                        ),
                    ),
                    column_shares=[1.15, 1.0],
                ),
                collapse_panels=True,
            )
        except Exception:
            return None

    def start(self) -> None:
        rr = self._rr
        rr.init(self._app_id, spawn=False)

        if self._save_rrd:
            rr.save(self._save_rrd)

        if self._serve_web:
            if hasattr(rr, "serve_grpc") and hasattr(rr, "serve_web_viewer"):
                blueprint = self._build_default_blueprint()
                grpc_kwargs = {
                    "bind_ip": "0.0.0.0",
                    "grpc_port": self._grpc_port,
                    "cors_allow_origin": ["*"],
                }
                if blueprint is not None:
                    grpc_kwargs["default_blueprint"] = blueprint
                self._server_uri = rr.serve_grpc(**grpc_kwargs)
                rr.serve_web_viewer(
                    bind_ip="0.0.0.0",
                    open_browser=False,
                    web_port=self._web_port,
                    connect_to=f"rerun+http://{self._public_host}:{self._grpc_port}/proxy",
                )
            elif hasattr(rr, "serve_web"):
                rr.serve_web(open_browser=False, web_port=self._web_port, ws_port=self._grpc_port)

        self._log_static_scene()

    def _set_time(self, rel_s: float, sequence: int) -> None:
        rr = self._rr
        if hasattr(rr, "set_time"):
            rr.set_time("time_s", duration=rel_s)
            rr.set_time("sequence", sequence=sequence)
        else:
            rr.set_time_seconds("time_s", rel_s)
            rr.set_time_sequence("sequence", sequence)

    def _log_scalar(self, path: str, value: float) -> None:
        rr = self._rr
        if hasattr(rr, "Scalars"):
            rr.log(path, rr.Scalars(float(value)))
        else:
            rr.log(path, rr.Scalar(float(value)))

    def _log_static_scene(self) -> None:
        rr = self._rr
        rr.log("world", rr.ViewCoordinates.RIGHT_HAND_Z_UP, static=True)
        # Fixed world coordinate axes (X=red, Y=green, Z=blue)
        rr.log(
            "world/axes",
            rr.Arrows3D(
                origins=[[0.0, 0.0, 0.0]] * 3,
                vectors=[[0.8, 0.0, 0.0], [0.0, 0.8, 0.0], [0.0, 0.0, 0.8]],
                colors=[[235, 64, 52], [46, 204, 113], [52, 152, 219]],
                labels=["World X", "World Y", "World Z (Up)"],
            ),
            static=True,
        )
        # Hull / IMU platform + vertical mast so roll & pitch oscillations are obvious in 3D
        rr.log(
            "world/hull/deck",
            rr.Boxes3D(
                centers=[[0.0, 0.0, 0.0], [0.0, 0.0, 0.25]],
                half_sizes=[[0.55, 0.24, 0.05], [0.03, 0.03, 0.22]],
                colors=[[41, 128, 185, 220], [241, 196, 15, 235]],
                labels=["Platform / Hull", "Mast"],
            ),
            static=True,
        )
        # Body frame axes attached to the rotating hull
        rr.log(
            "world/hull/body_axes",
            rr.Arrows3D(
                origins=[[0.0, 0.0, 0.0]] * 3,
                vectors=[[0.65, 0.0, 0.0], [0.0, 0.45, 0.0], [0.0, 0.0, 0.55]],
                colors=[[255, 110, 90], [110, 240, 140], [110, 190, 255]],
                labels=["Body X (Roll)", "Body Y (Pitch)", "Body Z (Yaw)"],
            ),
            static=True,
        )

    def log_sample(self, sample: MotionSample, est: OrientationEstimate) -> None:
        rr = self._rr
        if self._t0_s is None:
            self._t0_s = est.time_s
        rel_s = max(0.0, est.time_s - self._t0_s)
        self._set_time(rel_s, est.sequence)

        # 3D orientation transform (Rerun Quaternion takes xyzw)
        w, x, y, z = est.quat_wxyz
        rr.log(
            "world/hull",
            rr.Transform3D(
                translation=[0.0, 0.0, 0.0],
                quaternion=rr.Quaternion(xyzw=[x, y, z, w]),
            ),
        )

        # Mast tip trajectory in world coordinates to visualize oscillation decay / envelope
        R = quat_to_rotmat(np.array(est.quat_wxyz, dtype=np.float64))
        mast_tip = (R @ np.array([0.0, 0.0, 0.47], dtype=np.float64)).tolist()
        self._trail.append(mast_tip)
        if len(self._trail) >= 2:
            rr.log(
                "world/mast_trail",
                rr.LineStrips3D([list(self._trail)], colors=[[243, 156, 18]]),
            )

        # Dynamic (gravity-removed) linear acceleration vector in world frame (scaled for visibility)
        lin_w = est.linear_accel_world_m_s2
        rr.log(
            "world/vectors/linear_accel",
            rr.Arrows3D(
                origins=[[0.0, 0.0, 0.0]],
                vectors=[[lin_w[0] * 0.12, lin_w[1] * 0.12, lin_w[2] * 0.12]],
                colors=[[255, 140, 0]],
                labels=["a_lin"],
            ),
        )

        # 2D orientation & kinematics time series
        self._log_scalar("orientation/roll_deg", est.roll_deg)
        self._log_scalar("orientation/pitch_deg", est.pitch_deg)
        self._log_scalar("orientation/yaw_deg", est.yaw_deg)

        self._log_scalar("angular_rate/wx_roll_rad_s", est.omega_rad_s[0])
        self._log_scalar("angular_rate/wy_pitch_rad_s", est.omega_rad_s[1])
        self._log_scalar("angular_rate/wz_yaw_rad_s", est.omega_rad_s[2])

        self._log_scalar("angular_accel/ax_roll_rad_s2", est.alpha_rad_s2[0])
        self._log_scalar("angular_accel/ay_pitch_rad_s2", est.alpha_rad_s2[1])

        self._log_scalar("linear_accel_world/ax_m_s2", lin_w[0])
        self._log_scalar("linear_accel_world/ay_m_s2", lin_w[1])
        self._log_scalar("linear_accel_world/az_m_s2", lin_w[2])

        # Raw 3-accelerometer comparison
        if sample.mpu_accel.valid and sample.mpu_accel.xyz:
            ax, ay, az = sample.mpu_accel.xyz
            self._log_scalar("sensors_raw/mpu_accel/x", ax)
            self._log_scalar("sensors_raw/mpu_accel/y", ay)
            self._log_scalar("sensors_raw/mpu_accel/z", az)
        if sample.lsm_accel.valid and sample.lsm_accel.xyz:
            ax, ay, az = sample.lsm_accel.xyz
            self._log_scalar("sensors_raw/lsm_accel/x", ax)
            self._log_scalar("sensors_raw/lsm_accel/y", ay)
            self._log_scalar("sensors_raw/lsm_accel/z", az)
        if sample.adxl_accel.valid and sample.adxl_accel.xyz:
            ax, ay, az = sample.adxl_accel.xyz
            self._log_scalar("sensors_raw/adxl_accel/x", ax)
            self._log_scalar("sensors_raw/adxl_accel/y", ay)
            self._log_scalar("sensors_raw/adxl_accel/z", az)

    def log_damping_snapshot(self, time_s: float, sequence: int, metrics: Dict[str, AxisDampingMetrics]) -> None:
        if self._t0_s is None:
            self._t0_s = time_s
        self._set_time(max(0.0, time_s - self._t0_s), sequence)
        for axis in ("roll", "pitch"):
            m = metrics.get(axis)
            if not m:
                continue
            self._log_scalar(f"damping/{axis}/rms_deg", m.rms_deg)
            self._log_scalar(f"damping/{axis}/peak_to_peak_deg", m.peak_to_peak_deg)
            self._log_scalar(f"damping/{axis}/omega_max_rad_s", m.max_angular_rate_rad_s)
            if m.dominant_freq_hz is not None:
                self._log_scalar(f"damping/{axis}/dominant_freq_hz", m.dominant_freq_hz)
            if m.damping_ratio_zeta is not None:
                self._log_scalar(f"damping/{axis}/zeta", m.damping_ratio_zeta)

    def log_summary_report(self, metrics: Dict[str, AxisDampingMetrics], source_name: str) -> None:
        rr = self._rr
        report = format_damping_report(metrics, source_name=source_name)
        rr.log("report/damping_summary", rr.TextDocument(report), static=True)
