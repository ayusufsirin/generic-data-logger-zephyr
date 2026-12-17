"""Canonical data models shared across CSV/MQTT readers, EKF, damping analysis, and viewers."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Optional, Tuple

Vec3 = Tuple[float, float, float]

MOTION_CSV_COLUMNS: Tuple[str, ...] = (
    "time_ms",
    "sequence",
    "enabled_mask",
    "valid_mask",
    "mpu_accel_time_ms",
    "mpu_ax_m_s2",
    "mpu_ay_m_s2",
    "mpu_az_m_s2",
    "mpu_gyro_time_ms",
    "mpu_gx_rad_s",
    "mpu_gy_rad_s",
    "mpu_gz_rad_s",
    "lsm_accel_time_ms",
    "lsm_ax_m_s2",
    "lsm_ay_m_s2",
    "lsm_az_m_s2",
    "lsm_mag_time_ms",
    "lsm_mx_ut",
    "lsm_my_ut",
    "lsm_mz_ut",
    "adxl_accel_time_ms",
    "adxl_ax_m_s2",
    "adxl_ay_m_s2",
    "adxl_az_m_s2",
)

MOTION_CSV_HEADER: str = ",".join(MOTION_CSV_COLUMNS)


@dataclass(frozen=True, slots=True)
class SensorReading:
    """Single 3-axis sensor group reading (valid or absent)."""

    valid: bool = False
    time_ms: Optional[int] = None
    xyz: Optional[Vec3] = None

    def to_csv_fields(self) -> Tuple[str, str, str, str]:
        if not self.valid or self.xyz is None or self.time_ms is None:
            return ("", "", "", "")
        return (
            str(self.time_ms),
            f"{self.xyz[0]:.3f}",
            f"{self.xyz[1]:.3f}",
            f"{self.xyz[2]:.3f}",
        )


@dataclass(frozen=True, slots=True)
class MotionSample:
    """Canonical representation of one firmware motion_sample record.

    Both CsvMotionReader (SD CSV) and MqttMotionReader (motion/sample JSON)
    produce this identical structure.
    """

    time_ms: int
    sequence: int
    enabled_mask: int
    valid_mask: int
    mpu_accel: SensorReading = SensorReading()
    mpu_gyro: SensorReading = SensorReading()
    lsm_accel: SensorReading = SensorReading()
    lsm_mag: SensorReading = SensorReading()
    adxl_accel: SensorReading = SensorReading()

    @property
    def time_s(self) -> float:
        return self.time_ms * 1e-3

    def to_csv_row(self) -> str:
        fields = [
            str(self.time_ms),
            str(self.sequence),
            str(self.enabled_mask),
            str(self.valid_mask),
        ]
        for grp in (
            self.mpu_accel,
            self.mpu_gyro,
            self.lsm_accel,
            self.lsm_mag,
            self.adxl_accel,
        ):
            fields.extend(grp.to_csv_fields())
        return ",".join(fields)


@dataclass(frozen=True, slots=True)
class OrientationEstimate:
    """Output of an orientation / oscillation filter at one sample."""

    time_s: float
    sequence: int
    # Unit quaternion (w, x, y, z) transforming body frame -> world (ENU/Z-up) frame
    quat_wxyz: Tuple[float, float, float, float]
    # Intrinsic ZYX Euler angles in degrees (roll around X, pitch around Y, yaw around Z)
    roll_deg: float
    pitch_deg: float
    yaw_deg: float
    # Bias-corrected angular rate in body frame (rad/s)
    omega_rad_s: Vec3
    # Estimated gyroscope bias in body frame (rad/s)
    gyro_bias_rad_s: Vec3
    # Gravity-removed linear acceleration in body frame (m/s^2)
    linear_accel_body_m_s2: Vec3
    # Gravity-removed linear acceleration in world frame (m/s^2)
    linear_accel_world_m_s2: Vec3
    # Gravity vector expressed in body frame (m/s^2)
    gravity_body_m_s2: Vec3
    # Angular acceleration estimate in body frame (rad/s^2)
    alpha_rad_s2: Vec3
    # High-pass / zero-mean oscillation velocity & displacement in world frame
    velocity_world_m_s: Vec3 = (0.0, 0.0, 0.0)
    position_world_m: Vec3 = (0.0, 0.0, 0.0)


@dataclass(frozen=True, slots=True)
class AxisDampingMetrics:
    """Mechanical damping sizing inputs for a single rotational axis (roll or pitch)."""

    axis: str
    sample_count: int
    duration_s: float
    sample_rate_hz: float
    mean_deg: float
    rms_deg: float
    peak_to_peak_deg: float
    max_abs_deg: float
    dominant_freq_hz: Optional[float]
    dominant_period_s: Optional[float]
    spectral_bandwidth_hz: Optional[float]
    damping_ratio_zeta: Optional[float]
    log_decrement_delta: Optional[float]
    zeta_method: str
    max_angular_rate_rad_s: float
    rms_angular_rate_rad_s: float
    max_angular_accel_rad_s2: float
    psd_freqs_hz: Tuple[float, ...] = ()
    psd_power: Tuple[float, ...] = ()
