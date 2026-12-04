"""Tests of DemoView: the camera frame next to Vision's overlay (python -m vision --side-by-side)."""
from __future__ import annotations

import cv2
import numpy as np

import vision.__main__ as vision_main
from vision.demo_view import DemoView, side_by_side

BLUE, GREEN = (200, 0, 0), (0, 200, 0)  # BGR
OVERLAY_SIZE_PX = (64, 36)  # (width, height)
LABEL_FREE_ROWS = 12  # the labels are in the bottom corner of each half
VIDEO_FPS_HZ = 30.0


def camera_frame() -> np.ndarray:
    """A flat blue frame, larger than the overlay, as the camera frame is."""
    return np.full((90, 160, 3), BLUE, np.uint8)


def overlay() -> np.ndarray:
    return np.full((OVERLAY_SIZE_PX[1], OVERLAY_SIZE_PX[0], 3), GREEN, np.uint8)


def test_the_camera_frame_is_left_and_the_overlay_right_both_at_the_size_of_the_overlay():
    image = side_by_side(camera_frame(), overlay(), "camera")

    width_px, height_px = OVERLAY_SIZE_PX
    assert image.shape == (height_px, 2 * width_px, 3)
    assert (image[:LABEL_FREE_ROWS, :width_px] == BLUE).all()
    assert (image[:LABEL_FREE_ROWS, width_px:] == GREEN).all()


def test_each_half_has_its_label_in_the_bottom_corner():
    image = side_by_side(camera_frame(), overlay(), "camera")

    width_px = OVERLAY_SIZE_PX[0]
    assert (image[LABEL_FREE_ROWS:, :width_px] != BLUE).any()
    assert (image[LABEL_FREE_ROWS:, width_px:] != GREEN).any()


def test_the_images_that_were_given_are_not_drawn_on():
    frame, overlay_image = camera_frame(), overlay()

    side_by_side(frame, overlay_image, "camera")

    assert (frame == BLUE).all()
    assert (overlay_image == GREEN).all()


def test_every_shown_frame_is_written_to_the_video_file(tmp_path):
    video_path = tmp_path / "view.mp4"
    view = DemoView(VIDEO_FPS_HZ, "recorded clip", video_path=video_path, has_window=False)

    for _ in range(3):
        view.show(camera_frame(), overlay())
    view.close()

    video = cv2.VideoCapture(str(video_path))
    assert int(video.get(cv2.CAP_PROP_FRAME_COUNT)) == 3
    assert (int(video.get(cv2.CAP_PROP_FRAME_WIDTH)), int(video.get(cv2.CAP_PROP_FRAME_HEIGHT))) == (
        2 * OVERLAY_SIZE_PX[0], OVERLAY_SIZE_PX[1])


def test_a_view_without_a_window_and_without_a_file_can_be_shown_and_closed():
    view = DemoView(VIDEO_FPS_HZ, "camera", has_window=False)
    view.show(camera_frame(), overlay())
    view.close()


class FakeNode:
    """Stands in for VisionNode in vision.__main__: keeps the frame view it was given and shows it one frame."""

    views: list = []

    def __init__(self, variables, grabber, bus, calibrator, frame_view=None, **parts) -> None:  # clip_dir, overlay, …
        self._frame_view = frame_view
        FakeNode.views.append(frame_view)

    def run(self) -> None:
        if self._frame_view is not None:
            self._frame_view(camera_frame(), overlay())


def run_main(monkeypatch, arguments: list[str]) -> int:
    FakeNode.views = []
    monkeypatch.setattr(vision_main, "VisionNode", FakeNode)
    monkeypatch.setattr(vision_main, "Bus", lambda *args: None)
    return vision_main.main(arguments)


def test_save_view_gives_the_node_a_view_and_the_file_is_complete_when_main_returns(monkeypatch, tmp_path):
    video_path = tmp_path / "view.mp4"

    assert run_main(monkeypatch, ["--save-view", str(video_path)]) == 0

    assert FakeNode.views != [None]
    assert int(cv2.VideoCapture(str(video_path)).get(cv2.CAP_PROP_FRAME_COUNT)) == 1


def test_save_view_into_a_folder_that_does_not_exist_ends_before_the_node_is_made(monkeypatch, tmp_path):
    """A wrong file name must show up at once, not as a crash on the first frame, when Vision is already online."""
    assert run_main(monkeypatch, ["--save-view", str(tmp_path / "no_such_folder" / "view.mp4")]) == 1
    assert FakeNode.views == []


def test_save_view_with_a_name_that_is_not_an_mp4_ends_before_the_node_is_made(monkeypatch, tmp_path):
    assert run_main(monkeypatch, ["--save-view", str(tmp_path / "view.txt")]) == 1
    assert FakeNode.views == []


def test_a_view_can_be_closed_twice(tmp_path):
    view = DemoView(VIDEO_FPS_HZ, "camera", video_path=tmp_path / "view.mp4", has_window=False)
    view.show(camera_frame(), overlay())
    view.close()
    view.close()


def test_without_the_demo_options_the_node_gets_no_view(monkeypatch):
    assert run_main(monkeypatch, []) == 0
    assert FakeNode.views == [None]
