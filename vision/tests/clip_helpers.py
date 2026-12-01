"""Helpers of the clip tests in run_test.py (C-T3, C-T5): a bus that keeps what VisionNode publishes, and a clip
folder written in the format of `python -m vision --record`."""
from __future__ import annotations

from pathlib import Path

import numpy as np

from vision.clip_writer import ClipWriter

CLIP_PLAYBACK_START_S = 0.0


class RecordingBus:
    """Stands in for the shared Bus of VisionNode: keeps what it publishes (with the seq of the envelope, which
    VisionNode reads back), delivers nothing. EditMonitor publishes vision/edit_state from its own thread; every
    topic comes from one thread only and a list append is atomic, so no lock is needed."""

    def __init__(self) -> None:
        self.published: list[tuple[str, dict | bytes]] = []
        self._next_seq: dict[str, int] = {}

    def subscribe(self, pattern: str, callback) -> None:
        pass

    def connect(self) -> None:
        pass

    def close(self) -> None:
        pass

    def publish(self, topic: str, fields: dict | bytes) -> dict | bytes:
        seq = self._next_seq.get(topic, 0)
        self._next_seq[topic] = seq + 1
        msg = {**fields, "seq": seq} if isinstance(fields, dict) else fields
        self.published.append((topic, msg))
        return msg

    def messages(self, topic: str) -> list[dict]:
        return [fields for published_topic, fields in self.published if published_topic == topic]


def write_clip(clip_dir: Path, frames: list[np.ndarray], fps_hz: float,
               arrival_times_s: list[float] | None = None) -> None:
    """A clip folder (video.avi, arrival_times.csv). Without arrival times the frames come exactly every 1 / fps_hz."""
    if arrival_times_s is None:
        arrival_times_s = [CLIP_PLAYBACK_START_S + index / fps_hz for index in range(len(frames))]
    writer = ClipWriter(clip_dir, fps_hz)
    for frame, t_arrival_s in zip(frames, arrival_times_s):
        writer.write(frame, t_arrival_s)
    writer.close()
