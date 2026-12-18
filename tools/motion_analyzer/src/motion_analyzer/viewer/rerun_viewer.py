"""Memory-efficient Rerun 3D + 2D time-series & damping visualization sink.

Uses grouped multi-channel Scalars, static SeriesLines styling, columnar
rr.send_columns() batching, and downsampled 3D mast trail logging so the
32-bit WebAssembly Rerun Web Viewer stays far below its ~2.3 GiB memory cap
for both large CSV replays and long-running live MQTT streams.
"""

from __future__ import annotations

from collections import deque
from typing import Deque, Dict, Optional, Sequence

import numpy as np

from ..analysis.damping import format_damping_report
from ..filters.ekf import quat_to_rotmat
from ..models import AxisDampingMetrics, MotionSample, OrientationEstimate


def _import_rerun():
    import rerun as rr

    return rr


class RerunMotionViewer:
    """Streams 3D hull/platform orientation, vectors, raw sensors, and damping metrics to Rerun."""

    def __init__(
        self,
        app_id: str = "generic-data-logger-motion",
        *,
        serve_web: bool = True,
        web_port: int = 9090,
        grpc_port: int = 9876,
        public_host: str = "localhost",
        save_rrd: Optional[str] = None,
        trail_length: int = 25,
        trail_stride: int = 10,
        server_memory_limit: str = "128MiB",
        log_raw_sensors: bool = True,
    ) -> None:
        self._rr = _import_rerun()
        self._app_id = app_id
        self._serve_web = serve_web
        self._web_port = web_port
        self._grpc_port = grpc_port
        self._public_host = public_host
        self._save_rrd = save_rrd
        self._trail_stride = max(1, trail_stride)
        self._server_memory_limit = server_memory_limit
        self._log_raw_sensors = log_raw_sensors
        self._pos_path: Deque[list[float]] = deque(maxlen=trail_length)
        self._last_device_time_s: Optional[float] = None
        self._mono_time_s: float = 0.0
        self._mono_seq: int = 0
        self._sample_idx: int = 0
        self._server_uri: Optional[str] = None

    @property
    def web_url(self) -> Optional[str]:
        if not self._serve_web:
            return None
        return (
            f"http://{self._public_host}:{self._web_port}/"
            f"?url=rerun%2Bhttp%3A%2F%2F{self._public_host}%3A{self._grpc_port}%2Fproxy"
        )

    def _build_default_blueprint(self):
        try:
            import rerun.blueprint as rrb

            return rrb.Blueprint(
                rrb.Horizontal(
                    rrb.Spatial3DView(origin="world", name="3D Oscillation, Hull & Path"),
                    rrb.Vertical(
                        rrb.TimeSeriesView(origin="orientation", name="Roll / Pitch / Yaw (deg)"),
                        rrb.TimeSeriesView(origin="position_oscillation", name="3D Displacement Surge/Sway/Heave (m)"),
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

        if self._serve_web:
            if hasattr(rr, "serve_grpc") and hasattr(rr, "serve_web_viewer"):
                blueprint = self._build_default_blueprint()
                grpc_kwargs = {
                    "bind_ip": "0.0.0.0",
                    "grpc_port": self._grpc_port,
                    "server_memory_limit": self._server_memory_limit,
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
        elif self._save_rrd:
            rr.save(self._save_rrd)

        self._log_static_scene()

    def _set_time(self, rel_s: float, sequence: int) -> None:
        rr = self._rr
        if hasattr(rr, "set_time"):
            rr.set_time("time_s", duration=rel_s)
            rr.set_time("sequence", sequence=sequence)
        else:
            rr.set_time_seconds("time_s", rel_s)
            rr.set_time_sequence("sequence", sequence)

    def _log_series_style(self, path: str, names: list[str], colors: list[list[int]]) -> None:
        rr = self._rr
        if hasattr(rr, "SeriesLines"):
            rr.log(path, rr.SeriesLines(names=names, colors=colors), static=True)

    def _log_static_scene(self) -> None:
        rr = self._rr
        rr.log("world", rr.ViewCoordinates.RIGHT_HAND_Z_UP, static=True)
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
        # Static styling for dynamic vectors & mast tip marker (logged once, never repeated per frame)
        rr.log(
            "world/vectors/linear_accel",
            rr.Arrows3D.from_fields(colors=[[255, 140, 0]], labels=["a_lin"]),
            static=True,
        )
        rr.log(
            "world/mast_tip",
            rr.Points3D.from_fields(colors=[[243, 156, 18]], radii=[0.018]),
            static=True,
        )
        rr.log(
            "world/position_path",
            rr.LineStrips3D.from_fields(colors=[[0, 220, 255]], radii=[0.008]),
            static=True,
        )
        # Static styling for grouped time series (avoids repeating metadata on every frame)
        rgb = [[235, 64, 52], [46, 204, 113], [52, 152, 219]]
        self._log_series_style("orientation/angles_deg", ["Roll (deg)", "Pitch (deg)", "Yaw (deg)"], rgb)
        self._log_series_style("position_oscillation/xyz_m", ["Surge X (m)", "Sway Y (m)", "Heave Z (m)"], rgb)
        self._log_series_style("angular_rate/omega_rad_s", ["wx Roll (rad/s)", "wy Pitch (rad/s)", "wz Yaw (rad/s)"], rgb)
        self._log_series_style("angular_accel/alpha_rad_s2", ["alpha_x Roll", "alpha_y Pitch"], rgb[:2])
        self._log_series_style("linear_accel_world/m_s2", ["ax", "ay", "az"], rgb)
        self._log_series_style("damping/roll", ["RMS (deg)", "Peak-to-Peak (deg)", "omega_max (rad/s)", "f_n (Hz)", "zeta"], [
            [52, 152, 219], [155, 89, 182], [230, 126, 34], [46, 204, 113], [231, 76, 60]
        ])
        self._log_series_style("damping/pitch", ["RMS (deg)", "Peak-to-Peak (deg)", "omega_max (rad/s)", "f_n (Hz)", "zeta"], [
            [52, 152, 219], [155, 89, 182], [230, 126, 34], [46, 204, 113], [231, 76, 60]
        ])
        if self._log_raw_sensors:
            self._log_series_style("sensors_raw/mpu_accel", ["mpu_ax", "mpu_ay", "mpu_az"], rgb)
            self._log_series_style("sensors_raw/lsm_accel", ["lsm_ax", "lsm_ay", "lsm_az"], rgb)
            self._log_series_style("sensors_raw/adxl_accel", ["adxl_ax", "adxl_ay", "adxl_az"], rgb)

    def _advance_monotonic_time(self, device_time_s: float) -> float:
        """Map device uptime to a strictly monotonic viewer timeline across ESP32 reboots."""
        if self._last_device_time_s is None:
            self._last_device_time_s = device_time_s
            return self._mono_time_s
        dt = device_time_s - self._last_device_time_s
        self._last_device_time_s = device_time_s
        if dt <= 0.0 or dt > 5.0:
            # Device rebooted (uptime reset to 0) or paused: continue smoothly forward
            dt = 0.02
        self._mono_time_s += dt
        return self._mono_time_s

    def log_batch(
        self,
        samples: Sequence[MotionSample],
        estimates: Sequence[OrientationEstimate],
    ) -> None:
        """Columnar batch logging via rr.send_columns() — drastically reduces Rerun RAM usage."""
        if not estimates:
            return
        rr = self._rr

        n = len(estimates)
        rel_times = np.empty(n, dtype=np.float64)
        seqs = np.empty(n, dtype=np.int64)
        for i, e in enumerate(estimates):
            rel_times[i] = self._advance_monotonic_time(e.time_s)
            self._mono_seq += 1
            seqs[i] = self._mono_seq
        indexes = [
            rr.TimeColumn("time_s", duration=rel_times),
            rr.TimeColumn("sequence", sequence=seqs),
        ]

        # 3D hull orientation + oscillation position transforms (xyzw + xyz)
        quats_xyzw = np.empty((n, 4), dtype=np.float32)
        positions = np.empty((n, 3), dtype=np.float32)
        angles = np.empty((n, 3), dtype=np.float32)
        omegas = np.empty((n, 3), dtype=np.float32)
        alphas = np.empty((n, 2), dtype=np.float32)
        lin_w = np.empty((n, 3), dtype=np.float32)

        for i, e in enumerate(estimates):
            w, x, y, z = e.quat_wxyz
            quats_xyzw[i] = (x, y, z, w)
            positions[i] = e.position_world_m
            angles[i] = (e.roll_deg, e.pitch_deg, e.yaw_deg)
            omegas[i] = e.omega_rad_s
            alphas[i] = (e.alpha_rad_s2[0], e.alpha_rad_s2[1])
            lin_w[i] = e.linear_accel_world_m_s2

        rr.send_columns(
            "world/hull",
            indexes=indexes,
            columns=rr.Transform3D.columns(translation=positions, quaternion=quats_xyzw),
        )
        rr.send_columns(
            "orientation/angles_deg",
            indexes=indexes,
            columns=rr.Scalars.columns(scalars=angles),
        )
        rr.send_columns(
            "position_oscillation/xyz_m",
            indexes=indexes,
            columns=rr.Scalars.columns(scalars=positions),
        )
        rr.send_columns(
            "angular_rate/omega_rad_s",
            indexes=indexes,
            columns=rr.Scalars.columns(scalars=omegas),
        )
        rr.send_columns(
            "angular_accel/alpha_rad_s2",
            indexes=indexes,
            columns=rr.Scalars.columns(scalars=alphas),
        )
        rr.send_columns(
            "linear_accel_world/m_s2",
            indexes=indexes,
            columns=rr.Scalars.columns(scalars=lin_w),
        )

        # Downsampled columnar 3D position path, mast tip & dynamic accel vector (zero per-frame rr.log)
        trail_idx = []
        tip_list = []
        pos_origins = []
        vec_list = []
        path_idx = []
        path_strips = []
        for i, e in enumerate(estimates):
            self._sample_idx += 1
            if self._sample_idx % self._trail_stride != 0:
                continue
            pos_vec = np.array(e.position_world_m, dtype=np.float64)
            R = quat_to_rotmat(np.array(e.quat_wxyz, dtype=np.float64))
            tip = (pos_vec + R @ np.array([0.0, 0.0, 0.47], dtype=np.float64)).tolist()
            trail_idx.append(i)
            tip_list.append(tip)
            pos_origins.append(e.position_world_m)
            vec_list.append([
                e.linear_accel_world_m_s2[0] * 0.12,
                e.linear_accel_world_m_s2[1] * 0.12,
                e.linear_accel_world_m_s2[2] * 0.12,
            ])
            self._pos_path.append([float(pos_vec[0]), float(pos_vec[1]), float(pos_vec[2])])
            if len(self._pos_path) >= 2:
                path_idx.append(i)
                path_strips.append(list(self._pos_path))

        if trail_idx:
            sub_idx = [
                rr.TimeColumn("time_s", duration=rel_times[trail_idx]),
                rr.TimeColumn("sequence", sequence=seqs[trail_idx]),
            ]
            rr.send_columns(
                "world/mast_tip",
                indexes=sub_idx,
                columns=rr.Points3D.columns(
                    positions=np.asarray(tip_list, dtype=np.float32),
                ),
            )
            rr.send_columns(
                "world/vectors/linear_accel",
                indexes=sub_idx,
                columns=rr.Arrows3D.columns(
                    origins=np.asarray(pos_origins, dtype=np.float32),
                    vectors=np.asarray(vec_list, dtype=np.float32),
                ),
            )
        if path_idx:
            p_idx = [
                rr.TimeColumn("time_s", duration=rel_times[path_idx]),
                rr.TimeColumn("sequence", sequence=seqs[path_idx]),
            ]
            rr.send_columns(
                "world/position_path",
                indexes=p_idx,
                columns=rr.LineStrips3D.columns(strips=path_strips),
            )

        if self._log_raw_sensors and len(samples) == n:
            for attr, entity in (
                ("mpu_accel", "sensors_raw/mpu_accel"),
                ("lsm_accel", "sensors_raw/lsm_accel"),
                ("adxl_accel", "sensors_raw/adxl_accel"),
            ):
                valid_i = []
                vals = []
                for i, s in enumerate(samples):
                    grp = getattr(s, attr)
                    if grp.valid and grp.xyz is not None:
                        valid_i.append(i)
                        vals.append(grp.xyz)
                if valid_i:
                    s_idx = [
                        rr.TimeColumn("time_s", duration=rel_times[valid_i]),
                        rr.TimeColumn("sequence", sequence=seqs[valid_i]),
                    ]
                    rr.send_columns(
                        entity,
                        indexes=s_idx,
                        columns=rr.Scalars.columns(scalars=np.asarray(vals, dtype=np.float32)),
                    )

    def log_sample(self, sample: MotionSample, est: OrientationEstimate) -> None:
        """Convenience wrapper for single-sample callers / unit tests."""
        self.log_batch([sample], [est])

    def log_damping_snapshot(self, time_s: float, sequence: int, metrics: Dict[str, AxisDampingMetrics]) -> None:
        rr = self._rr
        self._set_time(self._mono_time_s, self._mono_seq)
        for axis in ("roll", "pitch"):
            m = metrics.get(axis)
            if not m:
                continue
            vals = [
                float(m.rms_deg),
                float(m.peak_to_peak_deg),
                float(m.max_angular_rate_rad_s),
                float(m.dominant_freq_hz) if m.dominant_freq_hz is not None else float("nan"),
                float(m.damping_ratio_zeta) if m.damping_ratio_zeta is not None else float("nan"),
            ]
            rr.log(f"damping/{axis}", rr.Scalars(vals))

    def log_summary_report(self, metrics: Dict[str, AxisDampingMetrics], source_name: str) -> None:
        rr = self._rr
        report = format_damping_report(metrics, source_name=source_name)
        rr.log("report/damping_summary", rr.TextDocument(report), static=True)
