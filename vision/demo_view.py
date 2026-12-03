"""DemoView: the camera frame next to Vision's overlay of the same frame, for every frame.

`python -m vision --side-by-side` shows it in a window, `--save-view FILE` writes it to a video file. The left half is
what the camera (or the recorded clip) gives, the right half what Vision makes of it: markers, walls, exit, distance
map, route and ball. VisionNode calls show() for every frame, so the view runs at the frame rate, not at image_rate_hz.

ASSUMPTION: not in the C.5 table; for the Dec 4 demo (C.9), like OverlayWindow (#52).
"""
from __future__ import annotations

from pathlib import Path

import cv2
import numpy as np

WINDOW_TITLE = "Ondos Vision: camera | Vision"
VISION_LABEL = "Vision"
GUI_EVENT_WAIT_MS = 1  # cv2.waitKey lets the window redraw; the frame loop must not wait longer
VIDEO_FOURCC = "mp4v"  # in every OpenCV build
VIDEO_FILE_SUFFIX = ".mp4"  # the file name of the saved view ends in it; OpenCV takes the container from the name
LABEL_FONT = cv2.FONT_HERSHEY_SIMPLEX
LABEL_FONT_SCALE = 0.55
LABEL_MARGIN_PX = (8, 10)  # from the left and from the bottom of its half
LABEL_BGR, LABEL_OUTLINE_BGR = (255, 255, 255), (0, 0, 0)
LABEL_THICKNESS_PX, LABEL_OUTLINE_THICKNESS_PX = 1, 3


class DemoView:
    """Shows and/or saves the side-by-side image of every frame."""

    def __init__(self, fps_hz: float, camera_label: str, video_path: Path | None = None,
                 has_window: bool = True) -> None:
        """camera_label: what the left half is, "camera" or "recorded clip". video_path: None = no file."""
        self._fps_hz = fps_hz
        self._camera_label = camera_label
        self._video_path = video_path
        self._has_window = has_window
        self._is_window_open = False
        self._video: cv2.VideoWriter | None = None  # opened with the first image, which gives the size

    def show(self, frame: np.ndarray, overlay: np.ndarray) -> None:
        """One frame of the camera and the overlay that Vision drew for it."""
        image = side_by_side(frame, overlay, self._camera_label)
        if self._has_window:
            self._show_in_window(image)
        if self._video_path is not None:
            self._write_to_video(image)

    def close(self) -> None:
        if self._video is not None:
            self._video.release()
            self._video = None
        if self._is_window_open:
            cv2.destroyWindow(WINDOW_TITLE)
            self._is_window_open = False

    def _show_in_window(self, image: np.ndarray) -> None:
        if not self._is_window_open:
            cv2.namedWindow(WINDOW_TITLE, cv2.WINDOW_NORMAL)  # can be resized and made full screen
            self._is_window_open = True
        cv2.imshow(WINDOW_TITLE, image)
        cv2.waitKey(GUI_EVENT_WAIT_MS)

    def _write_to_video(self, image: np.ndarray) -> None:
        if self._video is None:
            height_px, width_px = image.shape[:2]
            self._video = cv2.VideoWriter(str(self._video_path), cv2.VideoWriter_fourcc(*VIDEO_FOURCC), self._fps_hz,
                                          (width_px, height_px))
            if not self._video.isOpened():
                raise OSError(f"cannot write {self._video_path}")
        self._video.write(image)


def side_by_side(frame: np.ndarray, overlay: np.ndarray, camera_label: str) -> np.ndarray:
    """The camera frame, at the size of the overlay, left of the overlay; each half has its label."""
    height_px, width_px = overlay.shape[:2]
    camera = cv2.resize(frame, (width_px, height_px), interpolation=cv2.INTER_AREA)
    if camera.ndim == 2:
        camera = cv2.cvtColor(camera, cv2.COLOR_GRAY2BGR)
    image = np.hstack([camera, overlay])
    _draw_label(image, camera_label, left_px=0)
    _draw_label(image, VISION_LABEL, left_px=width_px)
    return image


def _draw_label(image: np.ndarray, text: str, left_px: int) -> None:
    position = (left_px + LABEL_MARGIN_PX[0], image.shape[0] - LABEL_MARGIN_PX[1])
    for colour, thickness in ((LABEL_OUTLINE_BGR, LABEL_OUTLINE_THICKNESS_PX), (LABEL_BGR, LABEL_THICKNESS_PX)):
        cv2.putText(image, text, position, LABEL_FONT, LABEL_FONT_SCALE, colour, thickness, cv2.LINE_AA)
