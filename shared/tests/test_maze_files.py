"""The maze files of the repository: shared/mazes/<maze_id>.json (IF-04)."""
from pathlib import Path

import pytest

from shared.mazes import MazeGrid, build_distance_map
from shared.mazes.planning import UNREACHABLE_STEPS

MAZES_DIR = Path(__file__).resolve().parents[2] / "shared/mazes"
MAZE_FILES = sorted(MAZES_DIR.glob("*.json"))
DEMO_FILE = MAZES_DIR / "demo.json"  # the demo maze of D-R1

every_maze_file = pytest.mark.parametrize("path", MAZE_FILES, ids=lambda path: path.name)


def test_demo_maze_file_is_there():
    assert DEMO_FILE in MAZE_FILES


@every_maze_file
def test_maze_file_matches_the_schema_and_is_a_valid_maze(path):
    assert MazeGrid.load(str(path)).validate()  # load() refuses a file that does not match maze_file.schema.json


@every_maze_file
def test_maze_file_is_named_by_its_maze_id(path):
    assert MazeGrid.load(str(path)).maze_id == path.stem


@every_maze_file
def test_maze_file_has_a_route_from_the_start_to_the_exit(path):
    """Design document, section 5.5: "at least one route" (#202). With more than one, Vision follows a shortest one."""
    maze = MazeGrid.load(str(path))
    if maze.start_cell is None:
        pytest.skip("the file has no start cell")
    start_row, start_col = maze.start_cell
    assert build_distance_map(maze)[start_row][start_col] != UNREACHABLE_STEPS
