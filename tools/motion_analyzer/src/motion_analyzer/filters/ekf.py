"""6-DoF / optional 9-DoF Error-State Multiplicative Quaternion EKF (ESKF).

Frame conventions:
- World frame (W): ENU / Z-up, static specific force g_w = [0, 0, +g]^T.
- Body frame (B): IMU sensor frame (MPU6050 by default).
- Quaternion q = (w, x, y, z) represents rotation R_{WB}: body -> world.
- Error state: dx = [dtheta (3), db_g (3)]^T with R_true = R * (I + [dtheta]_x).
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Optional

import numpy as np

from ..models import MotionSample, OrientationEstimate, SensorReading
from .base import OrientationFilter

GRAVITY_M_S2 = 9.80665


def _skew(v: np.ndarray) -> np.ndarray:
    x, y, z = float(v[0]), float(v[1]), float(v[2])
    return np.array(
        [
            [0.0, -z, y],
            [z, 0.0, -x],
            [-y, x, 0.0],
        ],
        dtype=np.float64,
    )


def _quat_normalize(q: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(q))
    if n < 1e-12:
        return np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float64)
    q_norm = q / n
    return -q_norm if q_norm[0] < 0.0 else q_norm


def _quat_mul(q1: np.ndarray, q2: np.ndarray) -> np.ndarray:
    w1, x1, y1, z1 = q1
    w2, x2, y2, z2 = q2
    return np.array(
        [
            w1 * w2 - x1 * x2 - y1 * y2 - z1 * z2,
            w1 * x2 + x1 * w2 + y1 * z2 - z1 * y2,
            w1 * y2 - x1 * z2 + y1 * w2 + z1 * x2,
            w1 * z2 + x1 * y2 - y1 * x2 + z1 * w2,
        ],
        dtype=np.float64,
    )


def _rotvec_to_quat(rv: np.ndarray) -> np.ndarray:
    angle = float(np.linalg.norm(rv))
    if angle < 1e-8:
        half = 0.5 * rv
        return _quat_normalize(np.array([1.0, half[0], half[1], half[2]], dtype=np.float64))
    axis = rv / angle
    half_angle = 0.5 * angle
    s = math.sin(half_angle)
    return _quat_normalize(np.array([math.cos(half_angle), axis[0] * s, axis[1] * s, axis[2] * s], dtype=np.float64))


def _rotvec_to_rotmat(rv: np.ndarray) -> np.ndarray:
    angle = float(np.linalg.norm(rv))
    if angle < 1e-8:
        return np.eye(3, dtype=np.float64) + _skew(rv)
    K = _skew(rv / angle)
    return np.eye(3, dtype=np.float64) + math.sin(angle) * K + (1.0 - math.cos(angle)) * (K @ K)


def quat_to_rotmat(q: np.ndarray) -> np.ndarray:
    """Return 3x3 rotation matrix R_{WB} (body -> world) for unit quaternion (w, x, y, z)."""
    w, x, y, z = q
    return np.array(
        [
            [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y)],
            [2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x)],
            [2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y)],
        ],
        dtype=np.float64,
    )


def euler_to_quat(roll_rad: float, pitch_rad: float, yaw_rad: float) -> np.ndarray:
    """Intrinsic ZYX Euler angles -> unit quaternion (w, x, y, z)."""
    cr, sr = math.cos(0.5 * roll_rad), math.sin(0.5 * roll_rad)
    cp, sp = math.cos(0.5 * pitch_rad), math.sin(0.5 * pitch_rad)
    cy, sy = math.cos(0.5 * yaw_rad), math.sin(0.5 * yaw_rad)
    return _quat_normalize(
        np.array(
            [
                cy * cp * cr + sy * sp * sr,
                cy * cp * sr - sy * sp * cr,
                cy * sp * cr + sy * cp * sr,
                sy * cp * cr - cy * sp * sr,
            ],
            dtype=np.float64,
        )
    )


def quat_to_euler_deg(q: np.ndarray) -> tuple[float, float, float]:
    """Unit quaternion (w, x, y, z) -> intrinsic ZYX (roll, pitch, yaw) in degrees."""
    w, x, y, z = float(q[0]), float(q[1]), float(q[2]), float(q[3])
    sinr_cosp = 2.0 * (w * x + y * z)
    cosr_cosp = 1.0 - 2.0 * (x * x + y * y)
    roll = math.atan2(sinr_cosp, cosr_cosp)

    sinp = 2.0 * (w * y - z * x)
    sinp = max(-1.0, min(1.0, sinp))
    pitch = math.asin(sinp)

    siny_cosp = 2.0 * (w * z + x * y)
    cosy_cosp = 1.0 - 2.0 * (y * y + z * z)
    yaw = math.atan2(siny_cosp, cosy_cosp)
    return (math.degrees(roll), math.degrees(pitch), math.degrees(yaw))


@dataclass(frozen=True)
class EkfConfig:
    """Tunable noise parameters for the 6-DoF/9-DoF ESKF."""

    accel_source: str = "mpu6050"  # "mpu6050" | "lsm303" | "adxl345"
    use_mag: bool = False  # Keep 6-DoF default until LSM303 mag calibration/D1 is closed
    gyro_noise_rad_s: float = 0.015  # White rate noise density proxy
    gyro_bias_rw_rad_s2: float = 0.0015  # Gyro bias random walk
    accel_noise_m_s2: float = 0.35  # Base accelerometer measurement sigma
    accel_dyn_gate_m_s2: float = 0.6  # Adaptive R inflation threshold for linear acceleration
    mag_yaw_noise_rad: float = 0.25  # Tilt-compensated yaw update sigma when use_mag=True
    max_dt_s: float = 0.25  # Clamp dt across pauses/gaps
    alpha_lpf_tau_s: float = 0.06  # Low-pass time constant for angular acceleration derivative
    enable_position: bool = True  # Zero-mean leaky double-integration for heave/sway/surge path
    pos_accel_hpf_tau_s: float = 1.5  # Removes slow residual gravity/accel bias (~0.11 Hz cutoff)
    pos_vel_leak_tau_s: float = 1.4  # Leaky velocity decay prevents unbounded drift
    pos_leak_tau_s: float = 1.6  # Soft return-to-origin when stationary
    pos_max_m: float = 2.5  # Soft safety clamp for visualization sanity
    enable_zupt_gyro_bias: bool = True  # Estimate 3-axis (incl. Z/yaw) gyro bias while stationary
    zupt_min_samples: int = 35  # ~0.70 s at 50 Hz before engaging stationary bias update
    zupt_gyro_span_rad_s: float = 0.03  # Max deviation from stationary window gyro reference
    zupt_accel_span_m_s2: float = 0.12  # Max 3D accel vector change (catches even ~0.7 deg tilt)
    zupt_gyro_abs_rad_s: float = 0.10  # Max residual |omega| while stationary
    zupt_accel_dev_m_s2: float = 0.35  # Max |norm(acc) - g| while stationary
    zupt_noise_rad_s: float = 0.02  # Pseudo-measurement noise for zero-rate bias update


class ErrorStateQuaternionEKF(OrientationFilter):
    """Error-state multiplicative quaternion EKF with gyro bias estimation.

    Uses adaptive accelerometer measurement gating so dynamic sway/heave
    oscillations do not corrupt roll/pitch estimates.
    """

    def __init__(self, config: Optional[EkfConfig] = None) -> None:
        self._cfg = config or EkfConfig()
        self.reset()

    def reset(self) -> None:
        self._initialized = False
        self._q = np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float64)
        self._bg = np.zeros(3, dtype=np.float64)
        self._P = np.diag([0.05, 0.05, 0.1, 0.01, 0.01, 0.01]).astype(np.float64)
        self._last_time_s: Optional[float] = None
        self._last_omega = np.zeros(3, dtype=np.float64)
        self._zupt_gyro_ref: Optional[np.ndarray] = None
        self._zupt_acc_ref: Optional[np.ndarray] = None
        self._zupt_count: int = 0
        self._alpha = np.zeros(3, dtype=np.float64)
        self._mag_ref_yaw: Optional[float] = None
        self._lin_bias_w = np.zeros(3, dtype=np.float64)
        self._vel_w = np.zeros(3, dtype=np.float64)
        self._pos_w = np.zeros(3, dtype=np.float64)

    def _select_accel(self, sample: MotionSample) -> SensorReading:
        if self._cfg.accel_source == "lsm303":
            return sample.lsm_accel
        if self._cfg.accel_source == "adxl345":
            return sample.adxl_accel
        return sample.mpu_accel

    def _init_from_accel(self, acc: np.ndarray, mag: Optional[np.ndarray]) -> None:
        norm = float(np.linalg.norm(acc))
        if norm < 1e-3:
            self._q = np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float64)
        else:
            g_b = acc / norm
            roll = math.atan2(float(g_b[1]), float(g_b[2]))
            pitch = math.atan2(-float(g_b[0]), math.hypot(float(g_b[1]), float(g_b[2])))
            yaw = 0.0
            self._q = euler_to_quat(roll, pitch, yaw)
            if self._cfg.use_mag and mag is not None and float(np.linalg.norm(mag)) > 1.0:
                R = quat_to_rotmat(self._q)
                m_w = R @ mag
                self._mag_ref_yaw = math.atan2(float(m_w[1]), float(m_w[0]))
        self._bg = np.zeros(3, dtype=np.float64)
        self._P = np.diag([0.02, 0.02, 0.05, 0.005, 0.005, 0.005]).astype(np.float64)
        self._initialized = True

    def _predict(self, omega_meas: np.ndarray, dt: float) -> np.ndarray:
        omega = omega_meas - self._bg
        dtheta = omega * dt
        self._q = _quat_normalize(_quat_mul(self._q, _rotvec_to_quat(dtheta)))

        F = np.eye(6, dtype=np.float64)
        F[0:3, 0:3] = _rotvec_to_rotmat(-dtheta)
        F[0:3, 3:6] = -np.eye(3, dtype=np.float64) * dt

        q_theta = (self._cfg.gyro_noise_rad_s ** 2) * dt
        q_bg = (self._cfg.gyro_bias_rw_rad_s2 ** 2) * dt
        Q = np.diag([q_theta, q_theta, q_theta, q_bg, q_bg, q_bg])

        self._P = F @ self._P @ F.T + Q
        return omega

    def _update_accel(self, acc_meas: np.ndarray) -> None:
        norm = float(np.linalg.norm(acc_meas))
        if norm < 0.2 * GRAVITY_M_S2 or norm > 4.0 * GRAVITY_M_S2:
            return

        R = quat_to_rotmat(self._q)
        g_w = np.array([0.0, 0.0, GRAVITY_M_S2], dtype=np.float64)
        a_hat = R.T @ g_w
        y = acc_meas - a_hat

        # Adaptive covariance inflation under linear acceleration
        dev = abs(norm - GRAVITY_M_S2)
        gate = max(self._cfg.accel_dyn_gate_m_s2, 1e-3)
        r_var = (self._cfg.accel_noise_m_s2 ** 2) * (1.0 + (dev / gate) ** 2)
        R_meas = np.eye(3, dtype=np.float64) * r_var

        # R_true^T * g_w = a_hat + [a_hat]_x * dtheta
        H = np.zeros((3, 6), dtype=np.float64)
        H[0:3, 0:3] = _skew(a_hat)

        S = H @ self._P @ H.T + R_meas
        K = self._P @ H.T @ np.linalg.inv(S)
        dx = K @ y

        I6 = np.eye(6, dtype=np.float64)
        IKH = I6 - K @ H
        self._P = IKH @ self._P @ IKH.T + K @ R_meas @ K.T
        self._P = 0.5 * (self._P + self._P.T)

        self._q = _quat_normalize(_quat_mul(self._q, _rotvec_to_quat(dx[0:3])))
        self._bg = self._bg + dx[3:6]

    def _update_mag_yaw(self, mag_meas: np.ndarray) -> None:
        norm = float(np.linalg.norm(mag_meas))
        if norm < 1.0 or norm > 500.0:
            return
        R = quat_to_rotmat(self._q)
        m_w = R @ mag_meas
        horiz = math.hypot(float(m_w[0]), float(m_w[1]))
        if horiz < 1.0:
            return
        meas_yaw = math.atan2(float(m_w[1]), float(m_w[0]))
        if self._mag_ref_yaw is None:
            self._mag_ref_yaw = meas_yaw
            return
        # Small yaw error wrapped to [-pi, pi]
        err = math.atan2(math.sin(self._mag_ref_yaw - meas_yaw), math.cos(self._mag_ref_yaw - meas_yaw))
        # World-Z rotation expressed in body frame: R^T * [0, 0, 1]^T
        z_body = R.T @ np.array([0.0, 0.0, 1.0], dtype=np.float64)
        H = np.zeros((1, 6), dtype=np.float64)
        H[0, 0:3] = z_body
        R_meas = np.array([[self._cfg.mag_yaw_noise_rad ** 2]], dtype=np.float64)
        S = float((H @ self._P @ H.T + R_meas)[0, 0])
        K = (self._P @ H.T) / S
        dx = (K * err).reshape(6)
        I6 = np.eye(6, dtype=np.float64)
        IKH = I6 - K @ H
        self._P = IKH @ self._P @ IKH.T + K @ R_meas @ K.T
        self._P = 0.5 * (self._P + self._P.T)
        self._q = _quat_normalize(_quat_mul(self._q, _rotvec_to_quat(dx[0:3])))
        self._bg = self._bg + dx[3:6]

    def _update_zupt_gyro_bias(self, gyro_meas: np.ndarray, acc_meas: Optional[np.ndarray]) -> None:
        """Update 3-axis gyro bias (including unobservable Z/yaw bias) when truly stationary."""
        if not self._cfg.enable_zupt_gyro_bias:
            return
        if self._zupt_gyro_ref is None or (acc_meas is not None and self._zupt_acc_ref is None):
            self._zupt_gyro_ref = gyro_meas.copy()
            self._zupt_acc_ref = acc_meas.copy() if acc_meas is not None else None
            self._zupt_count = 1
            return

        gyro_span = float(np.linalg.norm(gyro_meas - self._zupt_gyro_ref))
        res_g = float(np.linalg.norm(gyro_meas - self._bg))
        acc_ok = True
        if acc_meas is not None and self._zupt_acc_ref is not None:
            acc_span = float(np.linalg.norm(acc_meas - self._zupt_acc_ref))
            acc_norm_ok = abs(float(np.linalg.norm(acc_meas)) - GRAVITY_M_S2) < self._cfg.zupt_accel_dev_m_s2
            acc_ok = acc_norm_ok and (acc_span < self._cfg.zupt_accel_span_m_s2)

        if acc_ok and gyro_span < self._cfg.zupt_gyro_span_rad_s and res_g < self._cfg.zupt_gyro_abs_rad_s:
            self._zupt_count += 1
        else:
            self._zupt_gyro_ref = gyro_meas.copy()
            self._zupt_acc_ref = acc_meas.copy() if acc_meas is not None else None
            self._zupt_count = 1
            return

        if self._zupt_count < self._cfg.zupt_min_samples:
            return

        # Pseudo-measurement: gyro_meas = bg + noise (omega_true = 0)
        H = np.zeros((3, 6), dtype=np.float64)
        H[0:3, 3:6] = np.eye(3, dtype=np.float64)
        y = gyro_meas - self._bg
        R_meas = np.eye(3, dtype=np.float64) * (self._cfg.zupt_noise_rad_s ** 2)
        S = H @ self._P @ H.T + R_meas
        K = self._P @ H.T @ np.linalg.inv(S)
        dx = K @ y
        I6 = np.eye(6, dtype=np.float64)
        IKH = I6 - K @ H
        self._P = IKH @ self._P @ IKH.T + K @ R_meas @ K.T
        self._P = 0.5 * (self._P + self._P.T)
        self._bg = self._bg + dx[3:6]

    def update(self, sample: MotionSample) -> Optional[OrientationEstimate]:
        acc_reading = self._select_accel(sample)
        gyro_reading = sample.mpu_gyro
        mag_reading = sample.lsm_mag

        acc = np.array(acc_reading.xyz, dtype=np.float64) if (acc_reading.valid and acc_reading.xyz) else None
        gyro = np.array(gyro_reading.xyz, dtype=np.float64) if (gyro_reading.valid and gyro_reading.xyz) else None
        mag = np.array(mag_reading.xyz, dtype=np.float64) if (mag_reading.valid and mag_reading.xyz) else None

        t_s = sample.time_s
        dt = 0.0
        if not self._initialized:
            if acc is None:
                return None
            self._init_from_accel(acc, mag)
            self._last_time_s = t_s
            omega = gyro if gyro is not None else np.zeros(3, dtype=np.float64)
            self._last_omega = omega.copy()
            self._alpha = np.zeros(3, dtype=np.float64)
        else:
            dt = 0.0 if self._last_time_s is None else (t_s - self._last_time_s)
            self._last_time_s = t_s
            if dt <= 0.0 or dt > self._cfg.max_dt_s:
                dt = 0.02

            if gyro is not None:
                self._update_zupt_gyro_bias(gyro, acc)
                omega = self._predict(gyro, dt)
            else:
                omega = np.zeros(3, dtype=np.float64)

            if acc is not None:
                self._update_accel(acc)

            if self._cfg.use_mag and mag is not None:
                self._update_mag_yaw(mag)

            # Low-pass filtered angular acceleration estimate for damping torque/inertia sizing
            raw_alpha = (omega - self._last_omega) / dt
            beta = dt / (self._cfg.alpha_lpf_tau_s + dt)
            self._alpha = (1.0 - beta) * self._alpha + beta * raw_alpha
            self._last_omega = omega.copy()

        R = quat_to_rotmat(self._q)
        g_w = np.array([0.0, 0.0, GRAVITY_M_S2], dtype=np.float64)
        g_b = R.T @ g_w
        if acc is not None:
            lin_b = acc - g_b
            lin_w = R @ lin_b
        else:
            lin_b = np.zeros(3, dtype=np.float64)
            lin_w = np.zeros(3, dtype=np.float64)

        if self._cfg.enable_position and self._initialized:
            dt_pos = 0.02 if dt <= 0.0 else dt
            # High-pass filter residual linear acceleration bias
            a_alpha = dt_pos / (self._cfg.pos_accel_hpf_tau_s + dt_pos)
            self._lin_bias_w = (1.0 - a_alpha) * self._lin_bias_w + a_alpha * lin_w
            a_ac = lin_w - self._lin_bias_w

            # Faster zero-return when platform is nearly stationary (soft ZUPT)
            stationary = (float(np.linalg.norm(omega)) < 0.06) and (float(np.linalg.norm(a_ac)) < 0.18)
            scale = 0.45 if stationary else 1.0
            v_decay = math.exp(-dt_pos / max(0.1, self._cfg.pos_vel_leak_tau_s * scale))
            p_decay = math.exp(-dt_pos / max(0.1, self._cfg.pos_leak_tau_s * scale))

            self._vel_w = v_decay * self._vel_w + a_ac * dt_pos
            self._pos_w = p_decay * self._pos_w + self._vel_w * dt_pos

            p_norm = float(np.linalg.norm(self._pos_w))
            if p_norm > self._cfg.pos_max_m:
                self._pos_w *= self._cfg.pos_max_m / p_norm

        roll_deg, pitch_deg, yaw_deg = quat_to_euler_deg(self._q)
        return OrientationEstimate(
            time_s=t_s,
            sequence=sample.sequence,
            quat_wxyz=(float(self._q[0]), float(self._q[1]), float(self._q[2]), float(self._q[3])),
            roll_deg=roll_deg,
            pitch_deg=pitch_deg,
            yaw_deg=yaw_deg,
            omega_rad_s=(float(omega[0]), float(omega[1]), float(omega[2])),
            gyro_bias_rad_s=(float(self._bg[0]), float(self._bg[1]), float(self._bg[2])),
            linear_accel_body_m_s2=(float(lin_b[0]), float(lin_b[1]), float(lin_b[2])),
            linear_accel_world_m_s2=(float(lin_w[0]), float(lin_w[1]), float(lin_w[2])),
            gravity_body_m_s2=(float(g_b[0]), float(g_b[1]), float(g_b[2])),
            alpha_rad_s2=(float(self._alpha[0]), float(self._alpha[1]), float(self._alpha[2])),
            velocity_world_m_s=(float(self._vel_w[0]), float(self._vel_w[1]), float(self._vel_w[2])),
            position_world_m=(float(self._pos_w[0]), float(self._pos_w[1]), float(self._pos_w[2])),
        )
