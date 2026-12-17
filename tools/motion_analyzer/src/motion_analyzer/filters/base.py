"""Abstract interface for orientation/oscillation estimators."""

from __future__ import annotations

from abc import ABC, abstractmethod
from typing import Optional

from ..models import MotionSample, OrientationEstimate


class OrientationFilter(ABC):
    """Common filter adapter so EKF, VQF, Madgwick, etc. are interchangeable."""

    @abstractmethod
    def reset(self) -> None:
        """Reset internal state to uninitialized."""

    @abstractmethod
    def update(self, sample: MotionSample) -> Optional[OrientationEstimate]:
        """Process one MotionSample and return the updated orientation estimate."""
