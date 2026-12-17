"""python -m vision --camera N: the camera index is set at start (C.7, #270)."""
from __future__ import annotations

import pytest

import vision.__main__ as vision_main
from vision.vision_config import load_vision_config


class FakeNode:
    """Stands in for VisionNode in vision.__main__: keeps the camera index it was given."""

    camera_indexes: list[int] = []

    def __init__(self, variables, grabber, bus, calibrator, camera_index: int, **parts) -> None:
        FakeNode.camera_indexes.append(camera_index)

    def run(self) -> None:
        pass


def run_main(monkeypatch, arguments: list[str]) -> int:
    FakeNode.camera_indexes = []
    monkeypatch.setattr(vision_main, "VisionNode", FakeNode)
    monkeypatch.setattr(vision_main, "Bus", lambda *args: None)
    return vision_main.main(arguments)


def test_without_the_option_the_camera_of_the_config_file_is_used(monkeypatch):
    assert run_main(monkeypatch, []) == 0
    assert FakeNode.camera_indexes == [load_vision_config().camera_index]


def test_the_option_replaces_the_camera_of_the_config_file(monkeypatch):
    assert run_main(monkeypatch, ["--camera", "3"]) == 0
    assert FakeNode.camera_indexes == [3]


@pytest.mark.parametrize("text", ["-1", "1.5", "usb", "²"])
def test_a_camera_index_that_is_not_a_whole_number_ends_before_the_node_is_made(monkeypatch, text):
    with pytest.raises(SystemExit):
        run_main(monkeypatch, ["--camera", text])
    assert FakeNode.camera_indexes == []
