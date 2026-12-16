"""Start Vision from the repository root.

    python -m vision                      # USB camera (camera_index from config/vision_config.json)
    python -m vision --camera N           # USB camera N instead, for this run
    python -m vision --clip DIR           # play a recorded clip folder instead of the camera
    python -m vision --record DIR         # also save every frame and its arrival time to DIR
    python -m vision --show               # also show the overlay of vision/image in a local window
    python -m vision --side-by-side       # also show the camera frame next to its overlay, for every frame
    python -m vision --save-view FILE     # write that side-by-side view to a video file (.mp4)
"""
from __future__ import annotations

import argparse
import logging
import sys
from pathlib import Path

from shared import topics as T
from shared.bus import Bus
from vision.board_calibrator import BoardCalibrator
from vision.config_file import ConfigError
from vision.demo_view import VIDEO_FILE_SUFFIX, DemoView
from vision.frame_grabber import FrameGrabber
from vision.maze_reader import MazeReader
from vision.maze_scan_path import MazeScanPath
from vision.overlay_renderer import OverlayRenderer
from vision.overlay_window import OverlayWindow
from vision.vision_config import DEFAULT_CONFIG_PATH, load_vision_config
from vision.vision_node import VisionNode
from vision.vision_variables import DEFAULT_VARIABLES_PATH, VisionVariables

PROGRAM_ID = "vision"  # envelope writer and sys/online/vision (IF-03)
LOG_FORMAT = "%(asctime)s %(levelname)s %(name)s: %(message)s"
CAMERA_LABEL, CLIP_LABEL = "camera", "recorded clip"  # what the left half of the side-by-side view is

log = logging.getLogger("vision")


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="python -m vision", description="Ondos Vision (module C).")
    parser.add_argument("--config", type=Path, default=DEFAULT_CONFIG_PATH, help="Vision configuration file")
    parser.add_argument("--variables", type=Path, default=DEFAULT_VARIABLES_PATH, help="control variable definitions")
    # ASSUMPTION (#270): camera_index is set at start (C.7); --camera overrides the file for one run, like the
    # bridge's --port, so that the launcher can pass it without editing the file.
    parser.add_argument("--camera", type=_camera_index, help="USB camera index (default: camera_index of --config)")
    parser.add_argument("--clip", type=Path, help="play this recorded clip folder instead of the camera")
    parser.add_argument("--record", type=Path, help="record every frame and its arrival time to this folder")
    parser.add_argument("--show", action="store_true", help="show the overlay of vision/image in a local window")
    parser.add_argument("--side-by-side", action="store_true",
                        help="show the camera frame next to its overlay in a local window, for every frame")
    parser.add_argument("--save-view", type=Path, help="write that side-by-side view to this video file (.mp4)")
    parser.add_argument("--host", default=T.BROKER_HOST, help="MQTT broker host")
    parser.add_argument("--port", type=int, default=T.BROKER_TCP_PORT, help="MQTT broker port")
    return parser.parse_args(argv)


def _camera_index(text: str) -> int:
    """argparse type of --camera: a camera index is a whole number, 0 or more."""
    if not (text.isascii() and text.isdigit()):
        raise argparse.ArgumentTypeError(f"camera index must be a whole number, 0 or more, got {text!r}")
    return int(text)


def _demo_view(args: argparse.Namespace, fps_hz: float) -> DemoView | None:
    """The side-by-side view of --side-by-side (window) and --save-view (file); None without the two options."""
    if not args.side_by_side and args.save_view is None:
        return None
    if args.save_view is not None and not _is_view_file(args.save_view):
        # Found here, before Vision is online: the file is opened only with the first frame.
        raise FileNotFoundError(f"--save-view needs a {VIDEO_FILE_SUFFIX} file in a folder that exists, "
                                f"got {args.save_view}")
    camera_label = CAMERA_LABEL if args.clip is None else CLIP_LABEL
    return DemoView(fps_hz, camera_label, video_path=args.save_view, has_window=args.side_by_side)


def _is_view_file(path: Path) -> bool:
    return path.suffix.lower() == VIDEO_FILE_SUFFIX and path.resolve().parent.is_dir()


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    logging.basicConfig(level=logging.INFO, format=LOG_FORMAT)
    try:
        config = load_vision_config(args.config)
        variables = VisionVariables.load(args.variables)
        camera_index = config.camera_index if args.camera is None else args.camera
        grabber = FrameGrabber(config.frame_width_px, config.frame_height_px, config.camera_fps_hz)
        if args.record is not None:
            grabber.start_recording(args.record)
        calibrator = BoardCalibrator(config)
        maze_scan_path = MazeScanPath(MazeReader(config.maze_grid, variables, calibrator),
                                      is_plate_level=lambda: calibrator.is_plate_level)
        view = _demo_view(args, config.camera_fps_hz)
        node = VisionNode(variables, grabber, Bus(PROGRAM_ID, args.host, args.port), calibrator,
                          clip_dir=args.clip, maze_scan_path=maze_scan_path,
                          overlay_renderer=OverlayRenderer(calibrator, config, variables),
                          overlay_window=OverlayWindow() if args.show else None,
                          frame_view=None if view is None else view.show, camera_index=camera_index)
        try:
            node.run()
        finally:
            if view is not None:
                view.close()
    except (ConfigError, ConnectionError, FileExistsError, FileNotFoundError) as error:
        log.error("%s", error)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
