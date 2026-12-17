"""CSV adapter reading 24-column motion_XXXX.csv files produced by the firmware."""

from __future__ import annotations

import csv
import io
import pathlib
from typing import Iterator, Optional

from ..models import MOTION_CSV_COLUMNS, MotionSample, SensorReading
from .base import MotionReader


def _parse_group(row: list[str], start_idx: int) -> SensorReading:
    t_str = row[start_idx].strip()
    x_str = row[start_idx + 1].strip()
    y_str = row[start_idx + 2].strip()
    z_str = row[start_idx + 3].strip()
    if not (t_str and x_str and y_str and z_str):
        return SensorReading(valid=False)
    return SensorReading(
        valid=True,
        time_ms=int(t_str),
        xyz=(float(x_str), float(y_str), float(z_str)),
    )


def parse_csv_row(row: list[str]) -> MotionSample:
    """Parse one 24-column motion CSV row into a canonical MotionSample."""
    if len(row) != len(MOTION_CSV_COLUMNS):
        raise ValueError(f"Expected {len(MOTION_CSV_COLUMNS)} columns, got {len(row)}")
    return MotionSample(
        time_ms=int(row[0].strip()),
        sequence=int(row[1].strip()),
        enabled_mask=int(row[2].strip()),
        valid_mask=int(row[3].strip()),
        mpu_accel=_parse_group(row, 4),
        mpu_gyro=_parse_group(row, 8),
        lsm_accel=_parse_group(row, 12),
        lsm_mag=_parse_group(row, 16),
        adxl_accel=_parse_group(row, 20),
    )


class CsvMotionReader(MotionReader):
    """Reads firmware motion_XXXX.csv files into canonical MotionSample streams.

    Tolerates truncated final lines or corrupted NUL-filled regions (such as
    damaged SD media) while counting skipped rows explicitly.
    """

    def __init__(
        self,
        path: str | pathlib.Path,
        *,
        start_s: Optional[float] = None,
        end_s: Optional[float] = None,
        max_samples: Optional[int] = None,
    ) -> None:
        self._path = pathlib.Path(path)
        self._start_s = start_s
        self._end_s = end_s
        self._max_samples = max_samples
        self.rows_read: int = 0
        self.skipped_rows: int = 0
        self.nul_rows: int = 0

    @property
    def source_name(self) -> str:
        return str(self._path)

    def __iter__(self) -> Iterator[MotionSample]:
        self.rows_read = 0
        self.skipped_rows = 0
        self.nul_rows = 0
        t0_ms: Optional[int] = None

        with self._path.open("rb") as raw:
            text_stream = io.TextIOWrapper(raw, encoding="utf-8", errors="replace", newline="")
            header_seen = False
            for line in text_stream:
                if "\x00" in line:
                    self.nul_rows += 1
                    self.skipped_rows += 1
                    continue
                stripped = line.strip()
                if not stripped:
                    continue
                row = next(csv.reader([stripped]))
                if not header_seen and row and row[0].strip() == "time_ms":
                    header_seen = True
                    continue
                try:
                    sample = parse_csv_row(row)
                except (ValueError, IndexError):
                    self.skipped_rows += 1
                    continue

                if t0_ms is None:
                    t0_ms = sample.time_ms
                rel_s = (sample.time_ms - t0_ms) * 1e-3
                if self._start_s is not None and rel_s < self._start_s:
                    continue
                if self._end_s is not None and rel_s > self._end_s:
                    break

                self.rows_read += 1
                yield sample
                if self._max_samples is not None and self.rows_read >= self._max_samples:
                    break
