"""Turns a camera video into a clip folder that `python -m vision --clip` plays.

    python -m vision.tools.video_to_clip VIDEO CLIP_DIR [--max-frames N]      # from the repository root

Vision plays clip folders (video.avi and arrival_times.csv, vision/clip_format.py), not video files. A video taken
with a camera application, an .mp4 for example, is converted with this tool; a clip recorded by Vision itself
(`python -m vision --record DIR`) needs no conversion. The frames keep their size. The arrival time of frame i is
i / fps of the video, so the clip plays at the speed of the video.

ASSUMPTION: not in the design document. C.9 keeps a recorded clip as the backup of the demo; this tool makes one
from a video that was not recorded by Vision.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

import cv2

from vision.clip_writer import ClipWriter


def convert(video_path: Path, clip_dir: Path, max_frames: int | None = None) -> int:
    """Write the frames of the video (the first max_frames of them) as a clip folder. Returns the frame count.

    Raises FileNotFoundError when the video cannot be opened, FileExistsError when clip_dir holds a clip, and
    ValueError when no frame would be written: a clip folder without frames cannot be played, so none is made."""
    if max_frames is not None and max_frames < 1:
        raise ValueError(f"max_frames must be at least 1, got {max_frames}")
    video = cv2.VideoCapture(str(video_path))
    try:
        if not video.isOpened():
            raise FileNotFoundError(f"cannot open the video {video_path}")
        fps_hz = video.get(cv2.CAP_PROP_FPS)
        if fps_hz <= 0:
            raise ValueError(f"the video {video_path} gives no frame rate")
        return _write_clip(video, fps_hz, clip_dir, max_frames)
    finally:
        video.release()


def _write_clip(video: cv2.VideoCapture, fps_hz: float, clip_dir: Path, max_frames: int | None) -> int:
    is_read, frame = video.read()
    if not is_read:
        raise ValueError("the video has no frames")
    writer = ClipWriter(clip_dir, fps_hz)
    frame_count = 0
    try:
        while is_read and (max_frames is None or frame_count < max_frames):
            writer.write(frame, frame_count / fps_hz)
            frame_count += 1
            is_read, frame = video.read()
    finally:
        writer.close()
    return frame_count


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="python -m vision.tools.video_to_clip",
                                     description="Turn a camera video into a clip folder for python -m vision --clip.")
    parser.add_argument("video", type=Path, help="the video file, for example an .mp4 of the camera application")
    parser.add_argument("clip_dir", type=Path, help="the clip folder to write; it must not hold a clip yet")
    parser.add_argument("--max-frames", type=int, default=None, help="take only this many frames from the start")
    args = parser.parse_args(argv)
    try:
        frame_count = convert(args.video, args.clip_dir, args.max_frames)
    except (OSError, ValueError) as error:  # the video cannot be read, the folder holds a clip, no frame to write
        print(error, file=sys.stderr)
        return 1
    print(f"{args.clip_dir}: {frame_count} frames")
    return 0


if __name__ == "__main__":
    sys.exit(main())
