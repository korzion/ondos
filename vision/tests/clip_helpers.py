"""Helpers of the clip tests in run_test.py (C-T3, C-T5, C-T8): a bus that keeps what VisionNode publishes, a frame
grabber that sends commands at given frames, and a clip folder written in the format of `python -m vision --record`."""
from __future__ import annotations

import random
from pathlib import Path

import numpy as np

from shared.bus import now_s
from vision.clip_writer import ClipWriter

CLIP_PLAYBACK_START_S = 0.0
MS_PER_S = 1000.0


class RecordingBus:
    """Stands in for the shared Bus of VisionNode: keeps what it publishes (with the seq of the envelope, which
    VisionNode reads back) and when, delivers nothing. EditMonitor publishes vision/edit_state from its own thread;
    every topic comes from one thread only and a list append is atomic, so no lock is needed."""

    def __init__(self) -> None:
        self.published: list[tuple[str, dict | bytes, float]] = []  # (topic, message, laptop time of the publish)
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
        self.published.append((topic, msg, now_s()))
        return msg

    def messages(self, topic: str) -> list[dict]:
        return [msg for published_topic, msg, _ in self.published if published_topic == topic]

    def timed_messages(self, topic: str) -> list[tuple[float, dict]]:
        """(laptop time of the publish, message) of every message of the topic, in order."""
        return [(published_s, msg) for published_topic, msg, published_s in self.published
                if published_topic == topic]


class CommandGrabber:
    """The FrameGrabber of VisionNode, which also sends commands (cs/command fields) to the node before given frames,
    as the Control Station would, and keeps the arrival time of every frame it gives."""

    def __init__(self, grabber, commands_before_frames: dict[int, dict]) -> None:
        self.node = None
        self.arrival_times_s: list[float] = []
        self._grabber = grabber
        self._commands = commands_before_frames
        self._frames_read = 0

    def open_clip(self, clip_dir: Path) -> bool:
        return self._grabber.open_clip(clip_dir)

    def read(self):
        if self._frames_read in self._commands:
            self.node.on_command(self._commands[self._frames_read])
        self._frames_read += 1
        sample = self._grabber.read()
        if sample is not None:
            self.arrival_times_s.append(sample[1])
        return sample

    def is_clip_finished(self) -> bool:
        return self._grabber.is_clip_finished()

    def close(self) -> None:
        self._grabber.close()


def jittered_arrival_times_s(frame_count: int, fps_hz: float, jitter_ms: float, rng: random.Random) -> list[float]:
    """Frame arrival times every 1 / fps_hz, each moved by up to jitter_ms (and never before the previous one)."""
    period_s = 1.0 / fps_hz
    jitter_s = jitter_ms / MS_PER_S
    times_s = [CLIP_PLAYBACK_START_S]
    for frame in range(1, frame_count):
        planned_s = CLIP_PLAYBACK_START_S + frame * period_s + rng.uniform(-jitter_s, jitter_s)
        times_s.append(max(planned_s, times_s[-1]))
    return times_s


def write_clip(clip_dir: Path, frames: list[np.ndarray], fps_hz: float,
               arrival_times_s: list[float] | None = None) -> None:
    """A clip folder (video.avi, arrival_times.csv). Without arrival times the frames come exactly every 1 / fps_hz."""
    if arrival_times_s is None:
        arrival_times_s = [CLIP_PLAYBACK_START_S + index / fps_hz for index in range(len(frames))]
    writer = ClipWriter(clip_dir, fps_hz)
    for frame, t_arrival_s in zip(frames, arrival_times_s):
        writer.write(frame, t_arrival_s)
    writer.close()
