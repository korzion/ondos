"""Unit tests for in_hsv_range: a plain HSV range and a hue range that wraps through 179 to 0 (red)."""
from __future__ import annotations

import numpy as np
import pytest

from vision.hsv_range import in_hsv_range

RED_LOWEST = np.array([165, 120, 50], dtype=np.uint8)  # ball_h_min above ball_h_max: the hue wraps
RED_HIGHEST = np.array([10, 255, 255], dtype=np.uint8)


def is_inside(hsv: tuple[int, int, int], lowest: np.ndarray, highest: np.ndarray) -> bool:
    pixel = np.array([[hsv]], dtype=np.uint8)
    return bool(in_hsv_range(pixel, lowest, highest)[0, 0])


@pytest.mark.parametrize("hue, expected", [(4, False), (5, True), (15, True), (25, True), (26, False)])
def test_plain_range(hue, expected):
    lowest, highest = np.array([5, 100, 100], dtype=np.uint8), np.array([25, 255, 255], dtype=np.uint8)
    assert is_inside((hue, 200, 200), lowest, highest) is expected


@pytest.mark.parametrize("hue, expected", [(165, True), (170, True), (179, True), (0, True), (5, True),
                                           (10, True), (11, False), (100, False), (164, False)])
def test_wrapping_hue_range_covers_both_ends(hue, expected):
    assert is_inside((hue, 200, 200), RED_LOWEST, RED_HIGHEST) is expected


@pytest.mark.parametrize("hsv", [(176, 100, 200), (3, 100, 200), (176, 200, 40), (3, 200, 40)],
                         ids=["low-s-below-179", "low-s-past-0", "low-v-below-179", "low-v-past-0"])
def test_wrapping_range_keeps_the_saturation_and_value_limits(hsv):
    assert not is_inside(hsv, RED_LOWEST, RED_HIGHEST)


def test_a_single_hue_is_a_plain_range():
    lowest, highest = np.array([60, 0, 0], dtype=np.uint8), np.array([60, 255, 255], dtype=np.uint8)
    assert is_inside((60, 200, 200), lowest, highest)
    assert not is_inside((61, 200, 200), lowest, highest)
