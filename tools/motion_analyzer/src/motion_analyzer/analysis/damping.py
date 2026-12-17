"""Mechanical damping sizing metrics (f_n, T, zeta, delta, RMS, omega_max, alpha_max).

Designed to produce direct engineering inputs for viscous/hydraulic/TMD damper
design from either offline CSV sessions or live sliding windows.
"""

from __future__ import annotations

import collections
import math
from dataclasses import asdict
from typing import Deque, Dict, Optional, Sequence

import numpy as np
from scipy import signal

from ..models import AxisDampingMetrics, OrientationEstimate


def _estimate_sample_rate(times_s: np.ndarray) -> float:
    if len(times_s) < 2:
        return 0.0
    dts = np.diff(times_s)
    valid = dts[(dts > 1e-4) & (dts < 1.0)]
    if len(valid) == 0:
        return 0.0
    return float(1.0 / np.median(valid))


def _half_power_bandwidth(freqs: np.ndarray, psd: np.ndarray, peak_idx: int) -> Optional[float]:
    peak_val = float(psd[peak_idx])
    if peak_val <= 0.0:
        return None
    half_val = 0.5 * peak_val

    # Walk left
    left_f: Optional[float] = None
    for i in range(peak_idx, 0, -1):
        if psd[i - 1] <= half_val <= psd[i]:
            denom = float(psd[i] - psd[i - 1])
            frac = 0.0 if denom <= 0.0 else (half_val - float(psd[i - 1])) / denom
            left_f = float(freqs[i - 1] + frac * (freqs[i] - freqs[i - 1]))
            break

    # Walk right
    right_f: Optional[float] = None
    for i in range(peak_idx, len(psd) - 1):
        if psd[i + 1] <= half_val <= psd[i]:
            denom = float(psd[i] - psd[i + 1])
            frac = 0.0 if denom <= 0.0 else (half_val - float(psd[i + 1])) / denom
            right_f = float(freqs[i + 1] + frac * (freqs[i] - freqs[i + 1]))
            break

    if left_f is None or right_f is None or right_f <= left_f:
        return None
    return right_f - left_f


def _ringdown_log_decrement(
    centered: np.ndarray,
    fs: float,
    dominant_freq_hz: Optional[float],
) -> tuple[Optional[float], Optional[float]]:
    """Estimate logarithmic decrement delta and damping ratio zeta from decaying peaks.

    Looks for monotonically decaying oscillation peaks following the maximum
    excitation peak (ring-down / impulse-release test).
    """
    if len(centered) < 20 or fs <= 0.0:
        return (None, None)

    amp_rms = float(np.sqrt(np.mean(centered ** 2)))
    if amp_rms < 0.25:  # Practically stationary (noise floor)
        return (None, None)

    min_dist = max(2, int(0.6 * fs / dominant_freq_hz)) if (dominant_freq_hz and dominant_freq_hz > 0.05) else max(2, int(0.15 * fs))
    prominence = max(0.2 * amp_rms, 0.15)
    peaks, _ = signal.find_peaks(centered, distance=min_dist, prominence=prominence)
    if len(peaks) < 3:
        # Try negative half-cycle peaks in case the release started negative
        peaks, _ = signal.find_peaks(-centered, distance=min_dist, prominence=prominence)
        if len(peaks) < 3:
            return (None, None)
        amps = -centered[peaks]
    else:
        amps = centered[peaks]

    # Start at the largest peak and collect consecutive decaying peaks
    start_idx = int(np.argmax(amps))
    chain: list[float] = [float(amps[start_idx])]
    for val in amps[start_idx + 1 :]:
        v = float(val)
        if v <= 0.05 * chain[0]:
            break
        if v < chain[-1] * 0.99:
            chain.append(v)
        else:
            break

    if len(chain) < 3:
        return (None, None)

    # Fit ln(A_k) = c - delta * k over decaying cycle index k = 0, 1, ...
    k = np.arange(len(chain), dtype=np.float64)
    y = np.log(np.asarray(chain, dtype=np.float64))
    slope, _intercept = np.polyfit(k, y, 1)
    delta = float(-slope)
    if delta <= 1e-4 or delta > 5.0:
        return (None, None)
    zeta = delta / math.sqrt(4.0 * math.pi * math.pi + delta * delta)
    return (delta, zeta)


def analyze_axis_damping(
    axis: str,
    times_s: Sequence[float] | np.ndarray,
    angles_deg: Sequence[float] | np.ndarray,
    omega_rad_s: Sequence[float] | np.ndarray,
    alpha_rad_s2: Sequence[float] | np.ndarray,
    *,
    min_freq_hz: float = 0.05,
    max_freq_hz: float = 12.0,
) -> AxisDampingMetrics:
    """Compute frequency, damping ratio, and mechanical damper sizing metrics for one axis."""
    t = np.asarray(times_s, dtype=np.float64)
    ang = np.asarray(angles_deg, dtype=np.float64)
    omg = np.asarray(omega_rad_s, dtype=np.float64)
    alp = np.asarray(alpha_rad_s2, dtype=np.float64)

    n = len(ang)
    if n == 0:
        return AxisDampingMetrics(
            axis=axis,
            sample_count=0,
            duration_s=0.0,
            sample_rate_hz=0.0,
            mean_deg=0.0,
            rms_deg=0.0,
            peak_to_peak_deg=0.0,
            max_abs_deg=0.0,
            dominant_freq_hz=None,
            dominant_period_s=None,
            spectral_bandwidth_hz=None,
            damping_ratio_zeta=None,
            log_decrement_delta=None,
            zeta_method="insufficient_signal",
            max_angular_rate_rad_s=0.0,
            rms_angular_rate_rad_s=0.0,
            max_angular_accel_rad_s2=0.0,
        )

    duration_s = float(t[-1] - t[0]) if n >= 2 else 0.0
    fs = _estimate_sample_rate(t)
    mean_deg = float(np.mean(ang))
    centered = ang - mean_deg
    rms_deg = float(np.sqrt(np.mean(centered ** 2)))
    peak_to_peak_deg = float(np.max(ang) - np.min(ang))
    max_abs_deg = float(np.max(np.abs(centered)))
    max_omega = float(np.max(np.abs(omg))) if len(omg) else 0.0
    rms_omega = float(np.sqrt(np.mean(omg ** 2))) if len(omg) else 0.0
    max_alpha = float(np.max(np.abs(alp))) if len(alp) else 0.0

    dom_freq: Optional[float] = None
    dom_period: Optional[float] = None
    bw_hz: Optional[float] = None
    zeta: Optional[float] = None
    delta: Optional[float] = None
    method = "insufficient_signal"
    psd_freqs_out: tuple[float, ...] = ()
    psd_power_out: tuple[float, ...] = ()

    if n >= 32 and fs > 1.0 and rms_deg >= 0.1:
        nperseg = min(n, max(64, int(round(fs * 8.0))))
        nperseg = min(nperseg, n)
        freqs, psd = signal.welch(centered, fs=fs, nperseg=nperseg, detrend="constant")
        band = (freqs >= min_freq_hz) & (freqs <= min(max_freq_hz, 0.45 * fs))
        if np.any(band):
            bf = freqs[band]
            bp = psd[band]
            psd_freqs_out = tuple(float(x) for x in bf)
            psd_power_out = tuple(float(x) for x in bp)
            p_idx = int(np.argmax(bp))
            if float(bp[p_idx]) > 0.0:
                dom_freq = float(bf[p_idx])
                dom_period = 1.0 / dom_freq if dom_freq > 0.0 else None
                bw_hz = _half_power_bandwidth(bf, bp, p_idx)

        delta, zeta_rd = _ringdown_log_decrement(centered, fs, dom_freq)
        if zeta_rd is not None:
            zeta = zeta_rd
            method = "log_decrement"
        elif bw_hz is not None and dom_freq is not None and dom_freq > 0.0:
            zeta_bw = bw_hz / (2.0 * dom_freq)
            if 0.0 < zeta_bw < 1.0:
                zeta = zeta_bw
                delta = 2.0 * math.pi * zeta / math.sqrt(max(1e-9, 1.0 - zeta * zeta))
                method = "half_power_bandwidth"

    return AxisDampingMetrics(
        axis=axis,
        sample_count=n,
        duration_s=duration_s,
        sample_rate_hz=fs,
        mean_deg=mean_deg,
        rms_deg=rms_deg,
        peak_to_peak_deg=peak_to_peak_deg,
        max_abs_deg=max_abs_deg,
        dominant_freq_hz=dom_freq,
        dominant_period_s=dom_period,
        spectral_bandwidth_hz=bw_hz,
        damping_ratio_zeta=zeta,
        log_decrement_delta=delta,
        zeta_method=method,
        max_angular_rate_rad_s=max_omega,
        rms_angular_rate_rad_s=rms_omega,
        max_angular_accel_rad_s2=max_alpha,
        psd_freqs_hz=psd_freqs_out,
        psd_power=psd_power_out,
    )


def analyze_session_damping(estimates: Sequence[OrientationEstimate]) -> Dict[str, AxisDampingMetrics]:
    """Run full-session mechanical damping analysis for roll and pitch axes."""
    times = [e.time_s for e in estimates]
    roll = [e.roll_deg for e in estimates]
    pitch = [e.pitch_deg for e in estimates]
    wx = [e.omega_rad_s[0] for e in estimates]
    wy = [e.omega_rad_s[1] for e in estimates]
    ax = [e.alpha_rad_s2[0] for e in estimates]
    ay = [e.alpha_rad_s2[1] for e in estimates]
    return {
        "roll": analyze_axis_damping("roll", times, roll, wx, ax),
        "pitch": analyze_axis_damping("pitch", times, pitch, wy, ay),
    }


def metrics_to_json_dict(metrics: Dict[str, AxisDampingMetrics]) -> dict:
    """Serialize damping summary cleanly (omitting large PSD arrays for compact JSON)."""
    out = {}
    for axis, m in metrics.items():
        d = asdict(m)
        d.pop("psd_freqs_hz", None)
        d.pop("psd_power", None)
        out[axis] = d
    return out


def format_damping_report(metrics: Dict[str, AxisDampingMetrics], source_name: str = "") -> str:
    """Format a concise human-readable damping sizing report."""
    lines = ["=== Mechanical Damping Sizing Summary ==="]
    if source_name:
        lines.append(f"Source: {source_name}")
    for axis in ("roll", "pitch"):
        m = metrics.get(axis)
        if not m:
            continue
        fn_str = f"{m.dominant_freq_hz:.3f} Hz (T={m.dominant_period_s:.2f} s)" if m.dominant_freq_hz else "n/a (stationary/short)"
        zeta_str = (
            f"{m.damping_ratio_zeta:.4f} (delta={m.log_decrement_delta:.4f}, method={m.zeta_method})"
            if m.damping_ratio_zeta is not None and m.log_decrement_delta is not None
            else f"n/a ({m.zeta_method})"
        )
        lines.extend(
            [
                f"[{axis.upper()}] N={m.sample_count}, duration={m.duration_s:.2f}s, fs={m.sample_rate_hz:.2f} Hz",
                f"  Angle: mean={m.mean_deg:+.2f} deg, RMS={m.rms_deg:.2f} deg, p2p={m.peak_to_peak_deg:.2f} deg, max|dev|={m.max_abs_deg:.2f} deg",
                f"  Dominant oscillation: {fn_str}",
                f"  Damping ratio zeta:   {zeta_str}",
                f"  Damper inputs:        omega_max={m.max_angular_rate_rad_s:.3f} rad/s, omega_rms={m.rms_angular_rate_rad_s:.3f} rad/s, alpha_max={m.max_angular_accel_rad_s2:.3f} rad/s^2",
            ]
        )
    return "\n".join(lines)


class SlidingDampingTracker:
    """Maintains a rolling time window for live MQTT / streaming damping metrics."""

    def __init__(self, window_s: float = 15.0, update_interval_s: float = 1.0) -> None:
        self._window_s = window_s
        self._update_interval_s = update_interval_s
        self._buf: Deque[OrientationEstimate] = collections.deque()
        self._last_eval_s: Optional[float] = None

    def push(self, est: OrientationEstimate) -> Optional[Dict[str, AxisDampingMetrics]]:
        self._buf.append(est)
        cutoff = est.time_s - self._window_s
        while self._buf and self._buf[0].time_s < cutoff:
            self._buf.popleft()

        if self._last_eval_s is None:
            self._last_eval_s = est.time_s
            return None
        if (est.time_s - self._last_eval_s) < self._update_interval_s:
            return None
        self._last_eval_s = est.time_s
        if len(self._buf) < 32:
            return None
        return analyze_session_damping(list(self._buf))
