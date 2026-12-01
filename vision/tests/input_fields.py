"""Field checks of the test inputs in run_test.py (params.json): an input the test cannot use raises InputError, which
the test reports as one failed check instead of a traceback."""
from __future__ import annotations

import math


class InputError(ValueError):
    """An input the test cannot use."""


def is_number(value) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def whole_number(fields: dict, name: str, minimum: int) -> int:
    """fields[name], a whole number of at least minimum (int() would take 7.9 as 7 and true as 1)."""
    value = fields[name]
    if isinstance(value, bool) or not isinstance(value, int) or value < minimum:
        raise InputError(f"{name} must be a whole number of at least {minimum}, got {value!r}")
    return value


def number(fields: dict, name: str, minimum: float | None = None) -> float:
    """fields[name], a finite number (of at least minimum, when given)."""
    value = fields[name]
    if not is_number(value) or (minimum is not None and value < minimum):
        limit = "" if minimum is None else f" of at least {minimum:g}"
        raise InputError(f"{name} must be a number{limit}, got {value!r}")
    return float(value)


def numbers(fields: dict, name: str, count: int) -> list[float]:
    """fields[name], a list of count finite numbers."""
    value = fields[name]
    if not isinstance(value, list) or len(value) != count or not all(is_number(item) for item in value):
        raise InputError(f"{name} must be a list of {count} numbers, got {value!r}")
    return [float(item) for item in value]


def number_range(fields: dict, name: str) -> list[float]:
    """fields[name], [lowest, highest]."""
    lowest, highest = numbers(fields, name, 2)
    if lowest > highest:
        raise InputError(f"{name} must be [lowest, highest], got {fields[name]!r}")
    return [lowest, highest]


def whole_numbers(fields: dict, name: str, count: int, lowest: int, highest: int | None = None) -> list[int]:
    """fields[name], a list of count whole numbers from lowest (to highest, when given)."""
    value = fields[name]
    is_whole = [isinstance(item, int) and not isinstance(item, bool) and lowest <= item
                and (highest is None or item <= highest) for item in value] if isinstance(value, list) else []
    if len(is_whole) != count or not all(is_whole):
        limits = f"from {lowest}" if highest is None else f"from {lowest} to {highest}"
        raise InputError(f"{name} must be {count} whole numbers {limits}, got {value!r}")
    return value
