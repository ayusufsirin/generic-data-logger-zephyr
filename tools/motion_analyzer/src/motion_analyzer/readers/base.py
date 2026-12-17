"""Abstract adapter interface for all motion data sources (CSV, MQTT, etc.)."""

from __future__ import annotations

from abc import ABC, abstractmethod
from typing import Iterator

from ..models import MotionSample


class MotionReader(ABC):
    """Unified source adapter yielding canonical MotionSample records."""

    @property
    @abstractmethod
    def source_name(self) -> str:
        """Human-readable identifier of the source (file path or broker/topic)."""

    @property
    def is_live(self) -> bool:
        """Whether samples arrive asynchronously in real time."""
        return False

    @abstractmethod
    def __iter__(self) -> Iterator[MotionSample]:
        """Yield canonical MotionSample objects in arrival / chronological order."""

    def close(self) -> None:
        """Release underlying file handles or network connections."""

    def __enter__(self) -> "MotionReader":
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close()
