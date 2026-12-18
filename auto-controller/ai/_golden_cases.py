"""The observations of the golden vectors: an internal helper of weight_export, not a part of D.5.

Three kinds: one observation of zeros, situations of a game built with ObservationBuilder, and random
observations. In a game the observation values are near ±1; the larger random ones drive the action past its
limits, so the golden vectors also hold clipped actions.
"""
from __future__ import annotations

from typing import NamedTuple

import numpy as np

from ai.common.observation_builder import OBSERVATION_DTYPE, ObservationBuilder

RANDOM_SEED = 0
RANDOM_CASE_COUNT = 100
RANDOM_SIZES = (0.3, 1.0, 3.0, 10.0)  # standard deviation of the values, taken in turn


class Situation(NamedTuple):
    """The inputs of ObservationBuilder.build() for one moment of a game (bus units)."""

    name: str
    ball: dict[str, float]
    tilt: dict[str, float]
    previous_action: tuple[float, float]
    targets: list[list[float]]


LEVEL = {"tilt_x_deg": 0.0, "tilt_y_deg": 0.0}
ROUTE_AHEAD = [[-52.0, -78.0], [-26.0, -78.0], [-26.0, -52.0]]

SITUATIONS = (
    Situation("at rest at the start, level plate",
              {"x_mm": -78.0, "y_mm": -78.0, "vx_mm_s": 0.0, "vy_mm_s": 0.0}, LEVEL, (0.0, 0.0), ROUTE_AHEAD),
    Situation("rolling along the route",
              {"x_mm": -70.0, "y_mm": -77.0, "vx_mm_s": 80.0, "vy_mm_s": 5.0},
              {"tilt_x_deg": 1.2, "tilt_y_deg": 0.1}, (1.5, 0.0), ROUTE_AHEAD),
    Situation("rolling away from the route",
              {"x_mm": -60.0, "y_mm": -70.0, "vx_mm_s": -120.0, "vy_mm_s": 40.0},
              {"tilt_x_deg": -0.8, "tilt_y_deg": 0.6}, (-1.0, 0.5), ROUTE_AHEAD),
    Situation("fast ball",
              {"x_mm": 10.0, "y_mm": 20.0, "vx_mm_s": 400.0, "vy_mm_s": -350.0},
              {"tilt_x_deg": 2.5, "tilt_y_deg": -2.0}, (3.0, -2.5), [[26.0, 26.0], [52.0, 26.0], [52.0, 52.0]]),
    Situation("tilt and previous command at 4 degrees",
              {"x_mm": 0.0, "y_mm": 0.0, "vx_mm_s": 60.0, "vy_mm_s": -60.0},
              {"tilt_x_deg": 4.0, "tilt_y_deg": -4.0}, (4.0, -4.0), [[26.0, 0.0], [26.0, -26.0], [52.0, -26.0]]),
    Situation("one route point left",
              {"x_mm": 70.0, "y_mm": 60.0, "vx_mm_s": 30.0, "vy_mm_s": 20.0},
              {"tilt_x_deg": 0.5, "tilt_y_deg": 0.4}, (0.6, 0.4), [[78.0, 78.0]]),
    Situation("at rest on the target",
              {"x_mm": 78.0, "y_mm": 78.0, "vx_mm_s": 0.0, "vy_mm_s": 0.0}, LEVEL, (0.0, 0.0), [[78.0, 78.0]]),
    Situation("route points far from the ball",
              {"x_mm": -90.0, "y_mm": -90.0, "vx_mm_s": 10.0, "vy_mm_s": 10.0},
              LEVEL, (0.2, 0.2), [[78.0, -78.0], [78.0, 78.0], [-78.0, 78.0]]),
)


def golden_observations(observation_builder: ObservationBuilder) -> list[tuple[str, dict[str, np.ndarray]]]:
    """(name, observation) of every golden case; the situations are scaled with observation_builder."""
    spaces = ObservationBuilder.observation_space().spaces
    observations = [("all zero", {key: np.zeros(space.shape, OBSERVATION_DTYPE) for key, space in spaces.items()})]
    for situation in SITUATIONS:
        observations.append((situation.name, observation_builder.build(*situation[1:])))
    random = np.random.default_rng(RANDOM_SEED)
    for number in range(RANDOM_CASE_COUNT):
        size = RANDOM_SIZES[number % len(RANDOM_SIZES)]
        observations.append((f"random {number}, size {size}", _random_observation(random, size)))
    return observations


def _random_observation(random: np.random.Generator, size: float) -> dict[str, np.ndarray]:
    spaces = ObservationBuilder.observation_space().spaces
    return {key: (random.standard_normal(space.shape) * size).astype(OBSERVATION_DTYPE)
            for key, space in spaces.items()}
