// run_test of C · Vision (CONTRIBUTING rule 7): `run_test <TEST-ID>`.
// The other C tests are still in run_test.py until their parts are ported.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "input_fields.h"
#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/route.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/path_planner.h"

namespace {

using ondos::BoardPoint;
using ondos::Cell;
using ondos::DistanceMap;
using ondos::Json;
using ondos::MazeGrid;
using ondos::Route;
using ondos::RouteStatus;
using ondos::TestContext;
using ondos::vision::BallState;
using ondos::vision::PathPlanner;
using ondos::vision::tests::is_number;
using ondos::vision::tests::python_repr;

// ---------------------------------------------------------------- C-T7

constexpr double kPositionToleranceMm = 1e-6;  // the expected points are written with a few decimals
constexpr int kNoPathSteps = -1;                // plan/distance_map: no path from this cell to the exit
constexpr std::size_t kPointSize = 2;           // [x, y]
constexpr std::size_t kNumberTextSize = 32;

// The wall flags of the maze file format, written here so that the fit check does not depend on the planning code.
struct Side {
  std::uint8_t wall;
  int row_step;
  int col_step;
};
constexpr std::array<Side, 4> kSides = {{{1, 1, 0}, {2, 0, 1}, {4, -1, 0}, {8, 0, -1}}};  // N, E, S, W

// The fields of plan/route that the test compares, as the planner answers them.
struct RouteFields {
  std::string status;
  std::optional<Cell> ball_cell;
  std::vector<BoardPoint> target_points_mm;
  std::optional<int> distance_to_exit_cells;
};

// One route of an expected file. The positions are read as numbers; the other values stay as they are written
// until the fit check has judged them.
struct ExpectedRoute {
  BoardPoint ball_mm;
  Json status;
  Json ball_cell;  // null or {"row", "col"}
  std::vector<BoardPoint> target_points_mm;
  Json distance_to_exit_cells;
};

// ASSUMPTION (#59): the design document does not give the format of an expected file. `steps` is written with the
// values of plan/distance_map and every route with the fields of plan/route, for a ball at a given position.
struct ExpectedFile {
  Json maze_id;
  Json steps;  // not yet known to be a grid of whole numbers: the fit check decides
  std::vector<ExpectedRoute> routes;
};

struct MazeInputs {
  MazeGrid maze;
  ExpectedFile expected;
};

// The texts below are those of run_test.py, so both runners print the same lines. Only the reason of a file that
// cannot be read is the text of the C++ error.

std::string cell_text(Cell cell) { return "(" + std::to_string(cell.row) + ", " + std::to_string(cell.col) + ")"; }

std::string point_text(BoardPoint point) {
  return "(" + python_repr(Json(point.x_mm)) + ", " + python_repr(Json(point.y_mm)) + ")";
}

// Python's '{:g}' of a coordinate (6 significant digits).
std::string short_number(double value) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%g", value);
  return text;
}

std::string position_text(BoardPoint ball_mm) {
  return "(" + short_number(ball_mm.x_mm) + ", " + short_number(ball_mm.y_mm) + ") mm";
}

// A text as Python's repr() shows it: 'valid'.
std::string text_repr(std::string_view text) { return python_repr(Json(std::string(text))); }

// Python's str() of a value: a text without quotes, everything else as python_repr.
std::string plain_text(const Json& value) {
  return value.is_string() ? value.get<std::string>() : python_repr(value);
}

std::string route_text(const RouteFields& route) {
  std::string points;
  for (const BoardPoint& point : route.target_points_mm) {
    points += (points.empty() ? "" : ", ") + point_text(point);
  }
  return "{'status': " + text_repr(route.status) + ", 'ball_cell': " +
         (route.ball_cell ? cell_text(*route.ball_cell) : "None") + ", 'target_points_mm': [" + points +
         "], 'distance_to_exit_cells': " +
         (route.distance_to_exit_cells ? std::to_string(*route.distance_to_exit_cells) : "None") + "}";
}

// A coordinate of an expected file; a value that is not a number cannot be given to the planner.
double coordinate_mm(const Json& value) {
  if (!is_number(value)) {
    throw std::invalid_argument(python_repr(value) + " is not a coordinate in mm");
  }
  return value.get<double>();
}

BoardPoint point_from(const Json& pair) {
  if (!pair.is_array() || pair.size() != kPointSize) {
    throw std::invalid_argument(python_repr(pair) + " is not a point [x, y]");
  }
  return {coordinate_mm(pair[0]), coordinate_mm(pair[1])};
}

ExpectedRoute expected_route_from(const Json& route) {
  ExpectedRoute expected;
  expected.ball_mm = {coordinate_mm(route.at("x_mm")), coordinate_mm(route.at("y_mm"))};
  expected.status = route.at("status");
  expected.ball_cell = route.at("ball_cell");
  if (!expected.ball_cell.is_null() && !(expected.ball_cell.contains("row") && expected.ball_cell.contains("col"))) {
    throw std::invalid_argument("ball_cell " + python_repr(expected.ball_cell) + " has no row or col");
  }
  if (!route.at("target_points_mm").is_array()) {
    throw std::invalid_argument("target_points_mm is not a list of points");
  }
  for (const Json& pair : route.at("target_points_mm")) {
    expected.target_points_mm.push_back(point_from(pair));
  }
  expected.distance_to_exit_cells = route.at("distance_to_exit_cells");
  return expected;
}

// Throws when a field is missing, a position is not a number or routes is not a list.
ExpectedFile expected_file_from(const Json& file) {
  ExpectedFile expected;
  expected.maze_id = file.at("maze_id");
  expected.steps = file.at("steps");
  if (!file.at("routes").is_array()) {
    throw std::invalid_argument("routes is not a list");
  }
  for (const Json& route : file.at("routes")) {
    expected.routes.push_back(expected_route_from(route));
  }
  return expected;
}

// The maze and the parsed expected file of one params entry.
MazeInputs read_inputs(const TestContext& t, const Json& entry) {
  MazeGrid maze = MazeGrid::load(t.path(entry.at("maze_file").get<std::string>()));
  return {std::move(maze), expected_file_from(t.load_json(entry.at("expected_file").get<std::string>()))};
}

int steps_at(const DistanceMap& steps, Cell cell) {
  return steps.at(static_cast<std::size_t>(cell.row)).at(static_cast<std::size_t>(cell.col));
}

// The cells next to this one with no wall between them; the maze is valid, so its outer borders are closed.
std::vector<Cell> open_neighbours(const MazeGrid& maze, Cell cell) {
  std::vector<Cell> neighbours;
  for (const Side& side : kSides) {
    if ((maze.walls(cell) & side.wall) == 0) {
      neighbours.push_back(Cell{cell.row + side.row_step, cell.col + side.col_step});
    }
  }
  return neighbours;
}

// The smallest value among the open neighbours that have a path; empty when none has one.
std::optional<int> nearest_open_neighbour(const MazeGrid& maze, const DistanceMap& steps, Cell cell) {
  std::optional<int> nearest;
  for (const Cell neighbour : open_neighbours(maze, cell)) {
    const int value = steps_at(steps, neighbour);
    if (value >= 0 && (!nearest || value < *nearest)) {
      nearest = value;
    }
  }
  return nearest;
}

// The first rule of a distance map that this cell breaks, if any.
std::optional<std::string> cell_problem(const MazeGrid& maze, const DistanceMap& steps, Cell cell) {
  const int value = steps_at(steps, cell);
  const std::optional<int> nearest = nearest_open_neighbour(maze, steps, cell);
  const std::string is_value = "cell " + cell_text(cell) + " is " + std::to_string(value);
  if (value < kNoPathSteps) {
    return is_value + ", less than " + std::to_string(kNoPathSteps);
  }
  if ((cell == maze.exit_cell()) != (value == 0)) {
    return is_value + "; only the exit cell " + cell_text(maze.exit_cell()) + " is 0";
  }
  if (value > 0 && nearest != value - 1) {
    return is_value + ", but its nearest open neighbour is " +
           (nearest ? std::to_string(*nearest) : "none with a path") + ", not " + std::to_string(value - 1);
  }
  if (value == kNoPathSteps && nearest) {
    return is_value + ", but an open neighbour has a path";
  }
  return std::nullopt;
}

// A JSON whole number that an int can hold; true, 7.0 and 7.9 are not whole numbers.
bool is_whole_number(const Json& value) {
  if (value.is_number_unsigned()) {
    return value.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<int>::max());
  }
  return value.is_number_integer() && value.get<std::int64_t>() >= std::numeric_limits<int>::min() &&
         value.get<std::int64_t>() <= std::numeric_limits<int>::max();
}

bool is_steps_row(const MazeGrid& maze, const Json& row) {
  if (!row.is_array() || row.size() != static_cast<std::size_t>(maze.cols())) {
    return false;
  }
  for (const Json& value : row) {
    if (!is_whole_number(value)) {
      return false;
    }
  }
  return true;
}

bool is_steps_grid(const MazeGrid& maze, const Json& steps) {
  if (!steps.is_array() || steps.size() != static_cast<std::size_t>(maze.rows())) {
    return false;
  }
  for (const Json& row : steps) {
    if (!is_steps_row(maze, row)) {
      return false;
    }
  }
  return true;
}

bool is_same_point(BoardPoint got, BoardPoint expected) {
  return std::abs(got.x_mm - expected.x_mm) <= kPositionToleranceMm &&
         std::abs(got.y_mm - expected.y_mm) <= kPositionToleranceMm;
}

// Where a route from this cell may start: the exit marker, or the centre of an open neighbour one step nearer.
std::vector<BoardPoint> first_points(const MazeGrid& maze, const DistanceMap& steps, Cell cell) {
  if (steps_at(steps, cell) == 0) {
    return {maze.exit_mm()};
  }
  std::vector<BoardPoint> points;
  for (const Cell neighbour : open_neighbours(maze, cell)) {
    if (steps_at(steps, neighbour) == steps_at(steps, cell) - 1) {
      points.push_back(maze.cell_centre_mm(neighbour));
    }
  }
  return points;
}

bool has_status(const ExpectedRoute& route, RouteStatus status) {
  return route.status.is_string() && route.status.get<std::string>() == to_string(status);
}

// The first way a route without target points breaks its rules, if any.
std::optional<std::string> no_points_problem(const ExpectedRoute& route, RouteStatus status) {
  const std::string must_be = text_repr(to_string(status));
  if (!has_status(route, status)) {
    return "status is " + python_repr(route.status) + ", but it must be " + must_be;
  }
  if (!route.target_points_mm.empty()) {
    return "status is " + must_be + ", but there are target points";
  }
  if (!route.distance_to_exit_cells.is_null()) {
    return "status is " + must_be + ", but distance_to_exit_cells is " + plain_text(route.distance_to_exit_cells);
  }
  return std::nullopt;
}

// The first way a route from a cell with a path breaks its rules, if any; only the first point is checked.
// Which of two equally near neighbours comes first (N, E, S, W) is the rule of the planner: the "routes" check has
// it.
std::optional<std::string> valid_route_problem(const MazeGrid& maze, const DistanceMap& steps,
                                               const ExpectedRoute& route, Cell cell) {
  const int value = steps_at(steps, cell);
  const std::string steps_value =
      "steps[" + std::to_string(cell.row) + "][" + std::to_string(cell.col) + "] is " + std::to_string(value);
  if (!has_status(route, RouteStatus::kValid)) {
    return "status is " + python_repr(route.status) + ", but " + steps_value;
  }
  if (!is_whole_number(route.distance_to_exit_cells) || route.distance_to_exit_cells.get<int>() != value) {
    return "distance_to_exit_cells is " + python_repr(route.distance_to_exit_cells) + ", but " + steps_value;
  }
  if (route.target_points_mm.empty()) {
    return "there is no target point";
  }
  for (const BoardPoint first : first_points(maze, steps, cell)) {
    if (is_same_point(route.target_points_mm.front(), first)) {
      return std::nullopt;
    }
  }
  return "the first target point " + point_text(route.target_points_mm.front()) +
         " is not the next point towards the exit from steps[" + std::to_string(cell.row) + "][" +
         std::to_string(cell.col) + "]";
}

// The cell of the grid that ball_cell names; empty for null and for a row or col that is no cell of this maze.
std::optional<Cell> grid_cell(const MazeGrid& maze, const Json& ball_cell) {
  if (ball_cell.is_null() || !is_whole_number(ball_cell.at("row")) || !is_whole_number(ball_cell.at("col"))) {
    return std::nullopt;
  }
  const Cell cell{ball_cell.at("row").get<int>(), ball_cell.at("col").get<int>()};
  if (cell.row < 0 || cell.row >= maze.rows() || cell.col < 0 || cell.col >= maze.cols()) {
    return std::nullopt;
  }
  return cell;
}

// Why an expected route does not belong to the distance map, if it does not.
std::optional<std::string> route_problem(const MazeGrid& maze, const DistanceMap& steps, const ExpectedRoute& route) {
  const std::optional<Cell> cell = grid_cell(maze, route.ball_cell);
  std::optional<std::string> problem;
  if (route.ball_cell.is_null()) {
    problem = no_points_problem(route, RouteStatus::kInvalid);
  } else if (!cell) {
    problem = "ball_cell (" + python_repr(route.ball_cell.at("row")) + ", " + python_repr(route.ball_cell.at("col")) +
              ") is not a cell of the grid";
  } else if (steps_at(steps, *cell) == kNoPathSteps) {
    problem = no_points_problem(route, RouteStatus::kNoPath);
  } else {
    problem = valid_route_problem(maze, steps, route, *cell);
  }
  if (!problem) {
    return std::nullopt;
  }
  return "route at " + position_text(route.ball_mm) + ": " + *problem;
}

// Why the expected file does not belong to the maze file, if it does not.
// The rules are checked here and not by the planning code of shared/cpp, so the test decides itself whether an
// expected file belongs to its maze (the expected result is not the module's). They cover the distance map and,
// against it, the distance and the first point of every route.
std::optional<std::string> fit_problem(const MazeGrid& maze, const ExpectedFile& expected) {
  if (expected.maze_id != Json(maze.maze_id())) {
    return "the expected file is for maze " + python_repr(expected.maze_id);
  }
  if (!is_steps_grid(maze, expected.steps)) {
    return "steps is not a " + std::to_string(maze.rows()) + " x " + std::to_string(maze.cols()) +
           " grid of whole numbers";
  }
  const DistanceMap steps = expected.steps.get<DistanceMap>();
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      if (const auto problem = cell_problem(maze, steps, Cell{row, col})) {
        return problem;
      }
    }
  }
  for (const ExpectedRoute& route : expected.routes) {
    if (const auto problem = route_problem(maze, steps, route)) {
      return problem;
    }
  }
  return std::nullopt;
}

void check_distance_map(TestContext& t, const std::string& maze_name, const std::optional<DistanceMap>& got,
                        const DistanceMap& expected) {
  const std::string name = maze_name + ": distance map";
  if (!got) {
    t.check(name, false, "the planner gave no distance map");
    return;
  }
  int cells = 0;
  int different = 0;
  int unreachable = 0;
  std::string first_difference;
  for (std::size_t row = 0; row < expected.size(); ++row) {
    for (std::size_t col = 0; col < expected[row].size(); ++col) {
      ++cells;
      unreachable += expected[row][col] == kNoPathSteps ? 1 : 0;
      const int got_steps = got->at(row).at(col);  // a map of another shape throws: the suite fails the test
      if (got_steps == expected[row][col]) {
        continue;
      }
      if (++different == 1) {
        first_difference = "first (" + std::to_string(row) + ", " + std::to_string(col) + "): expected " +
                           std::to_string(expected[row][col]) + ", got " + std::to_string(got_steps);
      }
    }
  }
  if (different > 0) {
    t.check(name, false, std::to_string(different) + " cells differ; " + first_difference);
    return;
  }
  t.check(name, true, std::to_string(cells) + " cells, " + std::to_string(unreachable) + " cannot reach the exit");
}

// A visible ball at rest, measured at this position; the route does not use the speed of the ball.
BallState ball_at(BoardPoint position) {
  BallState ball;
  ball.x_mm = position.x_mm;
  ball.y_mm = position.y_mm;
  ball.is_visible = true;
  ball.meas_x_mm = position.x_mm;
  ball.meas_y_mm = position.y_mm;
  return ball;
}

RouteFields fields_of(const Route& route) {
  return {std::string(to_string(route.status)), route.ball_cell, route.target_points_mm,
          route.distance_to_exit_cells};
}

// A route of an expected file that fits its maze, in the types of the planner's answer.
RouteFields fields_of(const MazeGrid& maze, const ExpectedRoute& route) {
  RouteFields fields{route.status.get<std::string>(), grid_cell(maze, route.ball_cell), route.target_points_mm, {}};
  if (!route.distance_to_exit_cells.is_null()) {
    fields.distance_to_exit_cells = route.distance_to_exit_cells.get<int>();
  }
  return fields;
}

bool is_same_route(const RouteFields& got, const RouteFields& expected) {
  if (got.status != expected.status || got.ball_cell != expected.ball_cell ||
      got.distance_to_exit_cells != expected.distance_to_exit_cells ||
      got.target_points_mm.size() != expected.target_points_mm.size()) {
    return false;
  }
  for (std::size_t i = 0; i < got.target_points_mm.size(); ++i) {
    if (!is_same_point(got.target_points_mm[i], expected.target_points_mm[i])) {
      return false;
    }
  }
  return true;
}

std::string status_counts(const std::vector<ExpectedRoute>& routes) {
  std::string counts;
  for (const RouteStatus status : {RouteStatus::kValid, RouteStatus::kNoPath, RouteStatus::kInvalid}) {
    int count = 0;
    for (const ExpectedRoute& route : routes) {
      count += has_status(route, status) ? 1 : 0;
    }
    counts += (counts.empty() ? "" : ", ") + std::to_string(count) + " " + std::string(to_string(status));
  }
  return counts;
}

// The planner's route for a ball at every expected position; the expected file fits the maze.
void check_routes(TestContext& t, const MazeGrid& maze, const PathPlanner& planner,
                  const std::vector<ExpectedRoute>& expected_routes) {
  const std::string name = "maze " + maze.maze_id() + ": routes";
  if (expected_routes.empty()) {  // nothing to compare would pass without trying the planner
    t.check(name, false, "the expected file has no routes");
    return;
  }
  std::size_t wrong = 0;
  std::string first_wrong;
  for (const ExpectedRoute& expected_route : expected_routes) {
    const RouteFields expected = fields_of(maze, expected_route);
    const RouteFields got = fields_of(planner.route(ball_at(expected_route.ball_mm)));
    if (is_same_route(got, expected)) {
      continue;
    }
    if (++wrong == 1) {
      first_wrong = "; first at " + position_text(expected_route.ball_mm) + ": expected " + route_text(expected) +
                    ", got " + route_text(got);
    }
  }
  t.check(name, wrong == 0,
          std::to_string(expected_routes.size() - wrong) + " of " + std::to_string(expected_routes.size()) +
              " routes match (" + status_counts(expected_routes) + ")" + first_wrong);
}

// A ball on the start cell of a maze whose start cannot reach the exit gets no_path; false when not checked.
bool check_no_path(TestContext& t, const PathPlanner& planner, const MazeGrid& maze, const DistanceMap& steps) {
  if (!maze.start_cell() || steps_at(steps, *maze.start_cell()) != kNoPathSteps) {
    return false;
  }
  const std::string no_path(to_string(RouteStatus::kNoPath));
  const Route route = planner.route(ball_at(maze.cell_centre_mm(*maze.start_cell())));
  t.check("maze " + maze.maze_id() + " has no path from the start cell: status " + no_path,
          route.status == RouteStatus::kNoPath, "got " + std::string(to_string(route.status)));
  return true;
}

// The name of a params entry in the "can be read" check: its maze file, or the entry itself when it has none.
std::string entry_name(const Json& entry) {
  return plain_text(entry.is_object() && entry.contains("maze_file") ? entry.at("maze_file") : entry);
}

// ASSUMPTION (#59): the design document does not say which ball positions are tried. Every position in the expected
// file is tried: the centre of every cell and a few special points (off centre, on a cell border, outside the grid).
// The ball is visible and at rest, and a route point matches within kPositionToleranceMm.
// All checks of one maze; true when the no-path check was made.
bool check_maze(TestContext& t, const Json& entry) {
  std::optional<MazeInputs> inputs;
  try {
    inputs = read_inputs(t, entry);
  } catch (const std::exception& error) {  // a bad file is one failed check
    t.check(entry_name(entry) + " and its expected file can be read", false, error.what());
    return false;
  }
  const MazeGrid& maze = inputs->maze;
  const std::string maze_name = "maze " + maze.maze_id();
  if (!maze.validate()) {
    t.check(maze_name + " is a valid maze", false, "MazeGrid::validate() refuses it");
    return false;
  }
  const std::optional<std::string> problem = fit_problem(maze, inputs->expected);
  t.check(maze_name + ": the expected file fits the maze file", !problem, problem.value_or(""));
  if (problem) {
    return false;  // the planner is not judged with a file that does not belong to this maze
  }
  const DistanceMap expected_steps = inputs->expected.steps.get<DistanceMap>();
  PathPlanner planner;
  check_distance_map(t, maze_name, planner.build(maze), expected_steps);
  check_routes(t, maze, planner, inputs->expected.routes);
  return check_no_path(t, planner, maze, expected_steps);
}

void c_t7(TestContext& t) {
  static_cast<void>(t.path("params.json"));  // a missing file is reported by the suite, as in run_test.py
  Json entries;
  try {
    entries = t.load_json("params.json").at("mazes");
    if (!entries.is_array()) {
      throw std::invalid_argument("mazes is not a list");
    }
  } catch (const std::exception& error) {  // broken JSON or no list of mazes
    t.check("params.json can be read", false, error.what());
    return;
  }
  int no_path_mazes = 0;
  for (const Json& entry : entries) {
    no_path_mazes += check_maze(t, entry) ? 1 : 0;
  }
  t.check("the list has a maze without a path from its start cell", no_path_mazes > 0,
          no_path_mazes > 0 ? std::to_string(no_path_mazes) + " in the list"
                            : "none: add a maze whose start cell has -1 in steps (C-R7: one maze without a path)");
}

}  // namespace

int main(int argc, char** argv) {
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("C-T7", "Route", "C-R7", c_t7);
  return suite.main(argc, argv);
}
