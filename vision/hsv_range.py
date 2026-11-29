"""The HSV colour range of the C.7 colour variables (ball_*, exit_*), shared by BallTracker and MazeReader."""
from __future__ import annotations

import cv2
import numpy as np

MAX_HUE = 179  # OpenCV hue runs 0-179; red lies on both ends
HUE, SATURATION_AND_VALUE = 0, slice(1, 3)


def in_hsv_range(hsv: np.ndarray, lowest_hsv: np.ndarray, highest_hsv: np.ndarray) -> np.ndarray:
    """Mask (255 inside, 0 outside) of the pixels of an HSV image between the lowest and the highest (H, S, V).

    ASSUMPTION (#48): a lowest hue above the highest hue is a range that wraps through 179 to 0, as red does
    (ball_h_min 165, ball_h_max 10). Saturation and value never wrap."""
    if lowest_hsv[HUE] <= highest_hsv[HUE]:
        return cv2.inRange(hsv, lowest_hsv, highest_hsv)
    up_to_top_hue = np.array([MAX_HUE, *highest_hsv[SATURATION_AND_VALUE]], dtype=np.uint8)
    from_zero_hue = np.array([0, *lowest_hsv[SATURATION_AND_VALUE]], dtype=np.uint8)
    return cv2.inRange(hsv, lowest_hsv, up_to_top_hue) | cv2.inRange(hsv, from_zero_hue, highest_hsv)
