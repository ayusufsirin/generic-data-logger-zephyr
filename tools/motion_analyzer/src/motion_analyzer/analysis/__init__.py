"""Oscillation frequency and mechanical damping parameter extraction."""

from .damping import (
    SlidingDampingTracker,
    analyze_axis_damping,
    analyze_session_damping,
    format_damping_report,
)

__all__ = [
    "SlidingDampingTracker",
    "analyze_axis_damping",
    "analyze_session_damping",
    "format_damping_report",
]
