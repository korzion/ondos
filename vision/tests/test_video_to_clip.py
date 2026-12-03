"""Tests of vision/tools/video_to_clip.py: a camera video becomes a clip folder that ClipReader plays."""
from __future__ import annotations

import csv
from pathlib import Path

import cv2
import numpy as np
import pytest

from vision.clip_format import ARRIVAL_TIME_COLUMN, ARRIVAL_TIMES_FILE_NAME, VIDEO_FILE_NAME
from vision.clip_reader import ClipReader
from vision.tools.video_to_clip import convert

VIDEO_FPS_HZ = 10.0
FRAME_SIZE_PX = (64, 48)  # (width, height)
GREY_LEVELS = (20, 80, 140, 200, 250)  # one flat frame per level, so the frames can be told apart
LEVEL_TOLERANCE = 6  # MJPG is lossy


def write_camera_video(path: Path) -> Path:
    """A short video file, as a camera application would save it."""
    video = cv2.VideoWriter(str(path), cv2.VideoWriter_fourcc(*"MJPG"), VIDEO_FPS_HZ, FRAME_SIZE_PX)
    for level in GREY_LEVELS:
        video.write(np.full((FRAME_SIZE_PX[1], FRAME_SIZE_PX[0], 3), level, np.uint8))
    video.release()
    return path


def arrival_times_s(clip_dir: Path) -> list[float]:
    with open(clip_dir / ARRIVAL_TIMES_FILE_NAME, newline="", encoding="utf-8") as times_file:
        return [float(row[ARRIVAL_TIME_COLUMN]) for row in csv.DictReader(times_file)]


def test_every_frame_of_the_video_is_in_the_clip_with_the_gaps_of_the_video(tmp_path):
    clip_dir = tmp_path / "clip"

    frame_count = convert(write_camera_video(tmp_path / "camera.avi"), clip_dir)

    assert frame_count == len(GREY_LEVELS)
    assert (clip_dir / VIDEO_FILE_NAME).is_file()
    assert arrival_times_s(clip_dir) == pytest.approx([0.0, 0.1, 0.2, 0.3, 0.4])


def test_clip_reader_plays_the_frames_in_order_and_in_their_size(tmp_path):
    clip_dir = tmp_path / "clip"
    convert(write_camera_video(tmp_path / "camera.avi"), clip_dir)

    reader = ClipReader(clip_dir)
    frames = [reader.read()[0] for _ in GREY_LEVELS]

    assert reader.read() is None
    assert [frame.shape for frame in frames] == [(FRAME_SIZE_PX[1], FRAME_SIZE_PX[0], 3)] * len(GREY_LEVELS)
    assert [float(frame.mean()) for frame in frames] == pytest.approx(GREY_LEVELS, abs=LEVEL_TOLERANCE)


def test_max_frames_takes_only_the_start_of_the_video(tmp_path):
    clip_dir = tmp_path / "clip"

    assert convert(write_camera_video(tmp_path / "camera.avi"), clip_dir, max_frames=2) == 2
    assert arrival_times_s(clip_dir) == pytest.approx([0.0, 0.1])


@pytest.mark.parametrize("max_frames", [0, -3])
def test_max_frames_below_one_is_an_error_and_leaves_no_clip(tmp_path, max_frames):
    """A clip folder without frames cannot be played, so none is written."""
    with pytest.raises(ValueError, match="max_frames"):
        convert(write_camera_video(tmp_path / "camera.avi"), tmp_path / "clip", max_frames=max_frames)
    assert not (tmp_path / "clip").exists()


def test_a_video_that_cannot_be_opened_is_an_error_and_leaves_no_clip(tmp_path):
    with pytest.raises(FileNotFoundError, match="missing.mp4"):
        convert(tmp_path / "missing.mp4", tmp_path / "clip")
    assert not (tmp_path / "clip").exists()


def test_a_folder_that_already_holds_a_clip_is_not_overwritten(tmp_path):
    video_path = write_camera_video(tmp_path / "camera.avi")
    convert(video_path, tmp_path / "clip")

    with pytest.raises(FileExistsError):
        convert(video_path, tmp_path / "clip")
