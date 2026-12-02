"""Joins the pieces that a serial `readline()` returns into whole lines."""
from __future__ import annotations


class LineJoiner:
    """`readline()` returns a piece without the newline when its timeout hits in the middle of a line. The piece is kept
    and the next one is joined to it, so the line is not lost."""

    def __init__(self) -> None:
        self._pending = b""

    def add(self, piece: bytes) -> bytes | None:
        """Returns the whole line (with its newline) when `piece` finishes one, otherwise None."""
        self._pending += piece
        if not self._pending.endswith(b"\n"):
            return None
        line, self._pending = self._pending, b""
        return line
