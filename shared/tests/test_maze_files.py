"""The maze files of the repository: shared/mazes/<maze_id>.json (IF-04)."""
from pathlib import Path

import pytest

from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W, Cell

MAZES_DIR = Path(__file__).resolve().parents[2] / "shared/mazes"
MAZE_FILES = sorted(MAZES_DIR.glob("*.json"))
DEMO_FILE = MAZES_DIR / "demo.json"  # the demo maze of D-R1
NEIGHBOURS = ((WALL_N, 1, 0), (WALL_E, 0, 1), (WALL_S, -1, 0), (WALL_W, 0, -1))  # wall flag, row step, column step
ENOUGH_ROUTES = 2

every_maze_file = pytest.mark.parametrize("path", MAZE_FILES, ids=lambda path: path.name)


def count_routes(maze: MazeGrid, cell: Cell, visited: frozenset[Cell], limit: int) -> int:
    """Routes from the cell to the exit that enter no cell twice; the count stops at the limit."""
    if cell == maze.exit_cell:
        return 1
    row, col = cell
    count = 0
    for wall_flag, row_step, col_step in NEIGHBOURS:
        next_cell = (row + row_step, col + col_step)
        if count < limit and not maze.walls[row][col] & wall_flag and next_cell not in visited:
            count += count_routes(maze, next_cell, visited | {next_cell}, limit - count)
    return count


def test_demo_maze_file_is_there():
    assert DEMO_FILE in MAZE_FILES


@every_maze_file
def test_maze_file_matches_the_schema_and_is_a_valid_maze(path):
    assert MazeGrid.load(str(path)).validate()  # load() refuses a file that does not match maze_file.schema.json


@every_maze_file
def test_maze_file_is_named_by_its_maze_id(path):
    assert MazeGrid.load(str(path)).maze_id == path.stem


# ASSUMPTION (#202): section 5.5 wants "at least two routes" so that a blocked passage can be bypassed, and does
# not say how to count them. Counted here are different routes that enter no cell twice; that every passage can
# be bypassed is not checked.
@every_maze_file
def test_maze_file_has_at_least_two_routes_from_the_start_to_the_exit(path):
    """Design document, section 5.5: "at least two routes"."""
    maze = MazeGrid.load(str(path))
    if maze.start_cell is None:
        pytest.skip("the file has no start cell")
    assert count_routes(maze, maze.start_cell, frozenset({maze.start_cell}), ENOUGH_ROUTES) == ENOUGH_ROUTES
