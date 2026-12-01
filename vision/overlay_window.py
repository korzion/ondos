"""OverlayWindow: shows the overlay in a local window (python -m vision --show), for the Dec 4 demo, where no
Control Station runs to show vision/image. The only GUI code of Vision.

ASSUMPTION (#52): not in the C.5 table; the demo (C.9) shows the results "in the Vision window".
"""
from __future__ import annotations

import cv2
import numpy as np

WINDOW_TITLE = "Ondos Vision"
GUI_EVENT_WAIT_MS = 1  # cv2.waitKey lets the window redraw; the frame loop must not wait longer


class OverlayWindow:
    """A window that shows the last overlay image."""

    def show(self, image: np.ndarray) -> None:
        cv2.imshow(WINDOW_TITLE, image)
        cv2.waitKey(GUI_EVENT_WAIT_MS)

    def close(self) -> None:
        cv2.destroyWindow(WINDOW_TITLE)
