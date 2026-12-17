"""Unit tests for CSV/MQTT adapters, ESKF accuracy, damping extraction, and Rerun export."""

from __future__ import annotations

import json
import math
import pathlib

import numpy as np
import pytest

from motion_analyzer.analysis.damping import analyze_session_damping
from motion_analyzer.filters.ekf import (
    GRAVITY_M_S2,
    EkfConfig,
    ErrorStateQuaternionEKF,
    euler_to_quat,
    quat_to_rotmat,
)
from motion_analyzer.models import MOTION_CSV_HEADER, MotionSample, SensorReading
from motion_analyzer.readers import CsvMotionReader, parse_mqtt_payload
from motion_analyzer.viewer import RerunMotionViewer


def test_csv_and_mqtt_adapters_produce_identical_sample(tmp_path: pathlib.Path) -> None:
    payload = {
        "time_ms": 1240,
        "sequence": 62,
        "enabled_mask": 31,
        "valid_mask": 31,
        "mpu6050_accel": {"unit": "m/s2", "valid": True, "time_ms": 1241, "xyz": [-0.452, 7.958, -5.812]},
        "mpu6050_gyro": {"unit": "rad/s", "valid": True, "time_ms": 1241, "xyz": [0.012, -0.025, 0.004]},
        "lsm303dlhc_accel": {"unit": "m/s2", "valid": True, "time_ms": 1242, "xyz": [-0.440, 7.910, -5.800]},
        "lsm303dlhc_mag": {"unit": "uT", "valid": True, "time_ms": 1243, "xyz": [15.200, -22.100, 38.400]},
        "adxl345_accel": {"unit": "m/s2", "valid": True, "time_ms": 1244, "xyz": [-0.460, 7.940, -5.790]},
    }
    from_mqtt = parse_mqtt_payload(json.dumps(payload))

    csv_path = tmp_path / "roundtrip.csv"
    csv_path.write_text(f"{MOTION_CSV_HEADER}\n{from_mqtt.to_csv_row()}\n", encoding="utf-8")

    with CsvMotionReader(csv_path) as reader:
        rows = list(reader)

    assert len(rows) == 1
    assert rows[0] == from_mqtt


def test_csv_reader_tolerates_nul_corrupted_tail(tmp_path: pathlib.Path) -> None:
    sample = MotionSample(
        time_ms=100,
        sequence=1,
        enabled_mask=3,
        valid_mask=3,
        mpu_accel=SensorReading(True, 100, (0.0, 0.0, 9.807)),
        mpu_gyro=SensorReading(True, 100, (0.0, 0.0, 0.0)),
    )
    csv_path = tmp_path / "corrupt.csv"
    content = (f"{MOTION_CSV_HEADER}\n{sample.to_csv_row()}\n").encode("utf-8") + (b"\x00" * 1024)
    csv_path.write_bytes(content)

    reader = CsvMotionReader(csv_path)
    rows = list(reader)
    assert len(rows) == 1
    assert rows[0] == sample
    assert reader.nul_rows == 1
    assert reader.skipped_rows == 1


def test_eskf_static_tilt_and_zero_linear_accel() -> None:
    roll_true = math.radians(24.0)
    pitch_true = math.radians(-14.0)
    q_true = euler_to_quat(roll_true, pitch_true, 0.0)
    R_true = quat_to_rotmat(q_true)
    g_body = R_true.T @ np.array([0.0, 0.0, GRAVITY_M_S2])

    ekf = ErrorStateQuaternionEKF(EkfConfig())
    last_est = None
    for i in range(100):
        s = MotionSample(
            time_ms=i * 20,
            sequence=i,
            enabled_mask=3,
            valid_mask=3,
            mpu_accel=SensorReading(True, i * 20, tuple(float(v) for v in g_body)),
            mpu_gyro=SensorReading(True, i * 20, (0.0, 0.0, 0.0)),
        )
        last_est = ekf.update(s)

    assert last_est is not None
    assert last_est.roll_deg == pytest.approx(24.0, abs=0.25)
    assert last_est.pitch_deg == pytest.approx(-14.0, abs=0.25)
    assert np.linalg.norm(last_est.linear_accel_world_m_s2) < 0.05


def test_eskf_and_damping_recover_known_ringdown_parameters() -> None:
    """Synthetic underdamped roll oscillation with gyro bias -> verify f_n and zeta recovery."""
    fs = 50.0
    dt = 1.0 / fs
    duration_s = 25.0
    n = int(duration_s * fs)

    f_n_true = 0.55  # Hz (typical boat roll period ~1.82 s)
    zeta_true = 0.07
    omega_n = 2.0 * math.pi * f_n_true
    omega_d = omega_n * math.sqrt(1.0 - zeta_true ** 2)
    theta0_rad = math.radians(22.0)
    bias_true = np.array([0.03, -0.02, 0.01], dtype=np.float64)

    ekf = ErrorStateQuaternionEKF(EkfConfig())
    estimates = []
    roll_true_deg = []

    for k in range(n):
        t = k * dt
        # Hold tilted at theta0 for 1.0 s (physical heel-and-release test), then release cleanly
        if t < 1.0:
            phi = theta0_rad
            dphi = 0.0
        else:
            tau = t - 1.0
            env = math.exp(-zeta_true * omega_n * tau)
            # Continuous release with phi(0)=theta0 and dphi(0)=0
            c_sin = zeta_true / math.sqrt(1.0 - zeta_true ** 2)
            phi = theta0_rad * env * (math.cos(omega_d * tau) + c_sin * math.sin(omega_d * tau))
            dphi = -theta0_rad * env * (omega_n / math.sqrt(1.0 - zeta_true ** 2)) * math.sin(omega_d * tau)

        q = euler_to_quat(phi, 0.0, 0.0)
        R = quat_to_rotmat(q)
        g_body = R.T @ np.array([0.0, 0.0, GRAVITY_M_S2])
        gyro_meas = np.array([dphi, 0.0, 0.0]) + bias_true

        sample = MotionSample(
            time_ms=int(round(t * 1000.0)),
            sequence=k,
            enabled_mask=3,
            valid_mask=3,
            mpu_accel=SensorReading(True, int(round(t * 1000.0)), tuple(float(v) for v in g_body)),
            mpu_gyro=SensorReading(True, int(round(t * 1000.0)), tuple(float(v) for v in gyro_meas)),
        )
        est = ekf.update(sample)
        assert est is not None
        estimates.append(est)
        roll_true_deg.append(math.degrees(phi))

    roll_est_deg = np.array([e.roll_deg for e in estimates])
    rmse_deg = float(np.sqrt(np.mean((roll_est_deg - np.array(roll_true_deg)) ** 2)))
    assert rmse_deg < 1.5

    metrics = analyze_session_damping(estimates)
    roll_m = metrics["roll"]
    assert roll_m.dominant_freq_hz is not None
    assert roll_m.dominant_freq_hz == pytest.approx(f_n_true, abs=0.08)
    assert roll_m.zeta_method == "log_decrement"
    assert roll_m.damping_ratio_zeta is not None
    assert roll_m.damping_ratio_zeta == pytest.approx(zeta_true, abs=0.02)
    assert roll_m.max_angular_rate_rad_s > 0.8


def test_rerun_viewer_exports_rrd_file(tmp_path: pathlib.Path) -> None:
    rrd_path = tmp_path / "test_session.rrd"
    viewer = RerunMotionViewer(serve_web=False, save_rrd=str(rrd_path))
    viewer.start()

    ekf = ErrorStateQuaternionEKF(EkfConfig())
    ests = []
    for k in range(10):
        s = MotionSample(
            time_ms=k * 20,
            sequence=k,
            enabled_mask=3,
            valid_mask=3,
            mpu_accel=SensorReading(True, k * 20, (0.0, 0.0, GRAVITY_M_S2)),
            mpu_gyro=SensorReading(True, k * 20, (0.0, 0.0, 0.0)),
        )
        est = ekf.update(s)
        assert est is not None
        viewer.log_sample(s, est)
        ests.append(est)

    metrics = analyze_session_damping(ests)
    viewer.log_summary_report(metrics, source_name="unit-test")
    assert rrd_path.exists()
    assert rrd_path.stat().st_size > 0


def test_eskf_oscillation_position_tracking_and_zero_drift() -> None:
    """Verify high-pass leaky double-integration tracks heave amplitude and returns to 0 with bias."""
    fs = 50.0
    dt = 1.0 / fs
    ekf = ErrorStateQuaternionEKF(EkfConfig(enable_position=True))

    amp_m = 0.15
    freq_hz = 0.8
    omega = 2.0 * math.pi * freq_hz
    accel_bias_z = 0.05  # Constant accelerometer bias that would ruin raw double-integration

    z_osc = []
    z_tail = []
    for k in range(int(18.0 * fs)):
        t = k * dt
        if 2.0 <= t < 10.0:
            # Physically continuous start from rest: a(tau) = -A*w^2*cos(w*tau) -> v(tau) = -A*w*sin(w*tau) (zero DC step)
            az_dyn = -amp_m * (omega ** 2) * math.cos(omega * (t - 2.0))
        else:
            az_dyn = 0.0
        s = MotionSample(
            time_ms=int(round(t * 1000.0)),
            sequence=k,
            enabled_mask=3,
            valid_mask=3,
            mpu_accel=SensorReading(True, int(round(t * 1000.0)), (0.0, 0.0, GRAVITY_M_S2 + az_dyn + accel_bias_z)),
            mpu_gyro=SensorReading(True, int(round(t * 1000.0)), (0.0, 0.0, 0.0)),
        )
        est = ekf.update(s)
        assert est is not None
        if 5.0 <= t < 10.0:
            z_osc.append(est.position_world_m[2])
        if t >= 16.0:
            z_tail.append(abs(est.position_world_m[2]))

    # Steady-state oscillation half-peak-to-peak amplitude should match amp_m within 15%
    est_amp = 0.5 * (max(z_osc) - min(z_osc))
    assert est_amp == pytest.approx(amp_m, rel=0.15)
    # After stopping, position must smoothly return near 0 despite constant accel bias (no drift!)
    assert max(z_tail) < 0.02


def test_eskf_stationary_zupt_suppresses_yaw_bias_drift() -> None:
    """Verify stationary ZUPT estimates unobservable Z-axis gyro bias and halts yaw drift."""
    fs = 50.0
    dt = 1.0 / fs
    bias_true = np.array([0.025, -0.020, 0.040], dtype=np.float64)  # ~2.3 deg/s yaw bias
    ekf = ErrorStateQuaternionEKF(EkfConfig(enable_zupt_gyro_bias=True))

    yaws = []
    last_est = None
    for k in range(int(10.0 * fs)):
        t_ms = int(round(k * dt * 1000.0))
        s = MotionSample(
            time_ms=t_ms,
            sequence=k,
            enabled_mask=3,
            valid_mask=3,
            mpu_accel=SensorReading(True, t_ms, (0.0, 0.0, GRAVITY_M_S2)),
            mpu_gyro=SensorReading(True, t_ms, tuple(float(v) for v in bias_true)),
        )
        last_est = ekf.update(s)
        assert last_est is not None
        yaws.append(last_est.yaw_deg)

    assert last_est is not None
    # Without ZUPT, 0.04 rad/s over 10 s drifts ~23 deg; with ZUPT, yaw settles within < 2.5 deg
    assert max(abs(y) for y in yaws) < 2.5
    assert last_est.gyro_bias_rad_s[2] == pytest.approx(bias_true[2], abs=0.004)
    # Last 4 seconds should be rock-steady (< 0.2 deg drift)
    assert (max(yaws[-200:]) - min(yaws[-200:])) < 0.2
