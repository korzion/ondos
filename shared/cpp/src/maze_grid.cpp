#include "ondos/maze_grid.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "maze_cells.h"

namespace ondos {
namespace {

// The fields of a maze file (maze_file.schema.json), in the order they are written.
constexpr const char* kMazeId = "maze_id";
constexpr const char* kCellSizeMm = "cell_size_mm";
constexpr const char* kRows = "rows";
constexpr const char* kCols = "cols";
constexpr const char* kOriginXMm = "origin_x_mm";
constexpr const char* kOriginYMm = "origin_y_mm";
constexpr const char* kWalls = "walls";
constexpr const char* kWallThicknessMm = "wall_thickness_mm";
constexpr const char* kWallHeightMm = "wall_height_mm";
constexpr const char* kStartCell = "start_cell";
constexpr const char* kExitCell = "exit_cell";
constexpr const char* kExitXMm = "exit_x_mm";
constexpr const char* kExitYMm = "exit_y_mm";
constexpr const char* kExitRadiusMm = "exit_radius_mm";
constexpr const char* kBallDiameterMm = "ball_diameter_mm";
constexpr const char* kRow = "row";
constexpr const char* kCol = "col";
constexpr std::array<const char*, 15> kFileFields = {
    kMazeId,     kCellSizeMm, kRows,     kCols,    kOriginXMm,    kOriginYMm,     kWalls, kWallThicknessMm,
    kWallHeightMm, kStartCell, kExitCell, kExitXMm, kExitYMm, kExitRadiusMm, kBallDiameterMm};

constexpr int kAllWalls = kWallNorth | kWallEast | kWallSouth | kWallWest;
constexpr int kJsonIndentSpaces = 2;
constexpr double kCellCentreOffsetCells = 0.5;  // a cell centre is half a cell from the origin corner of the cell

// to_ascii(): every cell is one character, with one character for the wall between two cells.
constexpr int kAsciiCellStep = 2;
constexpr int kAsciiBorder = 1;  // the outer border takes one character before the first cell
constexpr std::array<int, 3> kAsciiWallSpan = {-1, 0, 1};  // a wall fills its character and the corner at each end
constexpr char kAsciiWall = '#';
constexpr char kAsciiOpen = '.';
constexpr char kAsciiStart = 'x';
constexpr char kAsciiExit = 'E';

[[noreturn]] void refuse(const std::string& problem) { throw std::runtime_error("not a maze file: " + problem); }

template <std::size_t Count>
void expect_only_fields(const Json& object, const std::array<const char*, Count>& fields, const std::string& of) {
  for (const auto& item : object.items()) {
    bool is_known = false;
    for (const char* field : fields) {
      is_known = is_known || item.key() == field;
    }
    if (!is_known) {
      refuse("unknown field " + item.key() + of);
    }
  }
}

const Json& required(const Json& object, const char* field) {
  const auto found = object.find(field);
  if (found == object.end()) {
    refuse(std::string("missing field ") + field);
  }
  return *found;
}

double number(const Json& value, const char* field) {
  if (!value.is_number()) {
    refuse(std::string(field) + " is not a number");
  }
  return value.get<double>();
}

double positive_number(const Json& value, const char* field) {
  const double result = number(value, field);
  if (!(result > 0.0)) {
    refuse(std::string(field) + " must be greater than 0");
  }
  return result;
}

// An integer of the schema is a number without a fraction, so 3.0 counts as 3.
int integer(const Json& value, const char* field, int minimum, int maximum = std::numeric_limits<int>::max()) {
  const double result = number(value, field);
  if (std::floor(result) != result || result < minimum || result > maximum) {
    refuse(std::string(field) + " must be an integer from " + std::to_string(minimum) + " to " +
           std::to_string(maximum));
  }
  return static_cast<int>(result);
}

Cell cell_from_json(const Json& value, const char* field) {
  if (!value.is_object()) {
    refuse(std::string(field) + " is not a cell");
  }
  expect_only_fields(value, std::array<const char*, 2>{kRow, kCol}, std::string(" in ") + field);
  return Cell{integer(required(value, kRow), field, 0), integer(required(value, kCol), field, 0)};
}

nlohmann::ordered_json cell_to_json(Cell cell) { return {{kRow, cell.row}, {kCol, cell.col}}; }

// The maze file with its fields in the order the Python MazeGrid wrote them, so a saved file reads the same.
nlohmann::ordered_json file_fields(const MazeGrid& maze) {
  nlohmann::ordered_json walls = nlohmann::ordered_json::array();
  for (int row = 0; row < maze.rows(); ++row) {
    nlohmann::ordered_json row_flags = nlohmann::ordered_json::array();
    for (int col = 0; col < maze.cols(); ++col) {
      row_flags.push_back(maze.walls(Cell{row, col}));
    }
    walls.push_back(std::move(row_flags));
  }
  nlohmann::ordered_json fields;
  fields[kMazeId] = maze.maze_id();
  fields[kCellSizeMm] = maze.cell_size_mm();
  fields[kRows] = maze.rows();
  fields[kCols] = maze.cols();
  fields[kOriginXMm] = maze.origin_mm().x_mm;
  fields[kOriginYMm] = maze.origin_mm().y_mm;
  fields[kWalls] = std::move(walls);
  fields[kWallThicknessMm] = maze.wall_thickness_mm();
  fields[kWallHeightMm] = maze.wall_height_mm();
  fields[kStartCell] = maze.start_cell() ? cell_to_json(*maze.start_cell()) : nlohmann::ordered_json(nullptr);
  fields[kExitCell] = cell_to_json(maze.exit_cell());
  fields[kExitXMm] = maze.exit_mm().x_mm;
  fields[kExitYMm] = maze.exit_mm().y_mm;
  fields[kExitRadiusMm] = maze.exit_radius_mm();
  fields[kBallDiameterMm] = maze.ball_diameter_mm();
  return fields;
}

bool has_closed_borders(const MazeGrid& maze) {
  const int last_row = maze.rows() - 1;
  const int last_col = maze.cols() - 1;
  for (int col = 0; col <= last_col; ++col) {
    if ((maze.walls(Cell{0, col}) & kWallSouth) == 0 || (maze.walls(Cell{last_row, col}) & kWallNorth) == 0) {
      return false;
    }
  }
  for (int row = 0; row <= last_row; ++row) {
    if ((maze.walls(Cell{row, 0}) & kWallWest) == 0 || (maze.walls(Cell{row, last_col}) & kWallEast) == 0) {
      return false;
    }
  }
  return true;
}

bool has_agreeing_neighbours(const MazeGrid& maze) {
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const int flags = maze.walls(Cell{row, col});
      if (col + 1 < maze.cols() &&
          ((flags & kWallEast) != 0) != ((maze.walls(Cell{row, col + 1}) & kWallWest) != 0)) {
        return false;
      }
      if (row + 1 < maze.rows() &&
          ((flags & kWallNorth) != 0) != ((maze.walls(Cell{row + 1, col}) & kWallSouth) != 0)) {
        return false;
      }
    }
  }
  return true;
}

bool has_start_and_exit_in_place(const MazeGrid& maze) {
  if (!is_in_grid(maze, maze.exit_cell())) {
    return false;
  }
  const std::optional<Cell> start = maze.start_cell();  // may be unknown until the game starts (IF-04)
  return !start || (is_in_grid(maze, *start) && *start != maze.exit_cell());
}

}  // namespace

MazeGrid MazeGrid::load(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.u8string());
  }
  try {
    return from_json(Json::parse(input));
  } catch (const Json::exception& error) {
    // Not only parse_error: a number too large for a double (1e999) is reported as out_of_range.
    throw std::runtime_error(path.u8string() + ": " + error.what());
  } catch (const std::runtime_error& error) {
    throw std::runtime_error(path.u8string() + ": " + error.what());
  }
}

MazeGrid MazeGrid::from_json(const Json& maze_file) {
  if (!maze_file.is_object()) {
    refuse("not a JSON object");
  }
  expect_only_fields(maze_file, kFileFields, "");

  MazeGrid maze;
  const Json& maze_id = required(maze_file, kMazeId);
  if (!maze_id.is_string()) {
    refuse(std::string(kMazeId) + " is not a string");
  }
  maze.maze_id_ = maze_id.get<std::string>();
  maze.cell_size_mm_ = positive_number(required(maze_file, kCellSizeMm), kCellSizeMm);
  maze.rows_ = integer(required(maze_file, kRows), kRows, 1);
  maze.cols_ = integer(required(maze_file, kCols), kCols, 1);
  maze.origin_mm_ = BoardPoint{number(required(maze_file, kOriginXMm), kOriginXMm),
                               number(required(maze_file, kOriginYMm), kOriginYMm)};
  maze.wall_thickness_mm_ = number(required(maze_file, kWallThicknessMm), kWallThicknessMm);
  maze.wall_height_mm_ = number(required(maze_file, kWallHeightMm), kWallHeightMm);
  const auto start_cell = maze_file.find(kStartCell);
  if (start_cell != maze_file.end() && !start_cell->is_null()) {
    maze.start_cell_ = cell_from_json(*start_cell, kStartCell);
  }
  maze.exit_cell_ = cell_from_json(required(maze_file, kExitCell), kExitCell);
  maze.exit_mm_ = BoardPoint{number(required(maze_file, kExitXMm), kExitXMm),
                             number(required(maze_file, kExitYMm), kExitYMm)};
  maze.exit_radius_mm_ = positive_number(required(maze_file, kExitRadiusMm), kExitRadiusMm);
  maze.ball_diameter_mm_ = positive_number(required(maze_file, kBallDiameterMm), kBallDiameterMm);

  // One flag per cell is kept, so walls must be a rows x cols grid here; Python found another shape in validate().
  const Json& walls = required(maze_file, kWalls);
  if (!walls.is_array() || walls.size() != static_cast<std::size_t>(maze.rows_)) {
    refuse("walls is not a rows x cols grid of wall flags");
  }
  for (const Json& row_flags : walls) {
    if (!row_flags.is_array() || row_flags.size() != static_cast<std::size_t>(maze.cols_)) {
      refuse("walls is not a rows x cols grid of wall flags");
    }
    for (const Json& flags : row_flags) {
      maze.walls_.push_back(static_cast<std::uint8_t>(integer(flags, kWalls, 0, kAllWalls)));
    }
  }
  return maze;
}

Json MazeGrid::to_json() const { return Json(file_fields(*this)); }

void MazeGrid::save(const std::filesystem::path& path) const {
  const std::string text = file_fields(*this).dump(kJsonIndentSpaces, ' ', true) + "\n";  // before the file is cut
  // Binary keeps LF on Windows too, so the file is byte-identical on every machine.
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
  output.flush();
  if (!output) {
    throw std::runtime_error("cannot write " + path.u8string());
  }
}

bool MazeGrid::validate() const {
  // In this order: the later checks need the earlier ones to hold.
  return has_closed_borders(*this) && has_agreeing_neighbours(*this) && has_start_and_exit_in_place(*this) &&
         cell_of(exit_mm_) == exit_cell_;
}

BoardPoint MazeGrid::cell_centre_mm(Cell cell) const {
  // Columns run along +x, rows along +y.
  return BoardPoint{origin_mm_.x_mm + (cell.col + kCellCentreOffsetCells) * cell_size_mm_,
                    origin_mm_.y_mm + (cell.row + kCellCentreOffsetCells) * cell_size_mm_};
}

std::optional<Cell> MazeGrid::cell_of(BoardPoint point) const {
  // ASSUMPTION: C.5 does not say what a point outside the grid gives. Nothing is returned there, so that a caller
  // cannot plan from a wrong cell.
  // floor, not a cast: a point just outside the -x or -y border must not round into row or column 0.
  const double row = std::floor((point.y_mm - origin_mm_.y_mm) / cell_size_mm_);
  const double col = std::floor((point.x_mm - origin_mm_.x_mm) / cell_size_mm_);
  if (!(row >= 0.0 && row < rows_ && col >= 0.0 && col < cols_)) {
    return std::nullopt;
  }
  return Cell{static_cast<int>(row), static_cast<int>(col)};
}

std::string MazeGrid::to_ascii() const {
  const int text_rows = kAsciiCellStep * rows_ + kAsciiBorder;
  const int text_cols = kAsciiCellStep * cols_ + kAsciiBorder;
  std::vector<std::string> text(static_cast<std::size_t>(text_rows),
                                std::string(static_cast<std::size_t>(text_cols), kAsciiOpen));
  const auto at = [&](int text_row, int text_col) -> char& {
    return text.at(static_cast<std::size_t>(text_row)).at(static_cast<std::size_t>(text_col));
  };
  // The far row is the first line of the text, so a higher row is a lower text row.
  const auto text_row_of = [&](Cell cell) { return kAsciiCellStep * (rows_ - 1 - cell.row) + kAsciiBorder; };
  const auto text_col_of = [&](Cell cell) { return kAsciiCellStep * cell.col + kAsciiBorder; };

  for (int row = 0; row < rows_; ++row) {
    for (int col = 0; col < cols_; ++col) {
      const Cell cell{row, col};
      for (const NeighbourStep& step : kNeighbourSteps) {
        if ((walls(cell) & step.wall) == 0) {
          continue;
        }
        for (const int along : kAsciiWallSpan) {
          at(text_row_of(cell) - step.row_step + along * std::abs(step.col_step),
             text_col_of(cell) + step.col_step + along * std::abs(step.row_step)) = kAsciiWall;
        }
      }
    }
  }
  if (start_cell_ && is_in_grid(*this, *start_cell_)) {
    at(text_row_of(*start_cell_), text_col_of(*start_cell_)) = kAsciiStart;
  }
  if (is_in_grid(*this, exit_cell_)) {
    at(text_row_of(exit_cell_), text_col_of(exit_cell_)) = kAsciiExit;
  }

  std::string drawing;
  for (const std::string& line : text) {
    drawing += drawing.empty() ? line : "\n" + line;
  }
  return drawing;
}

const std::string& MazeGrid::maze_id() const { return maze_id_; }

int MazeGrid::rows() const { return rows_; }

int MazeGrid::cols() const { return cols_; }

double MazeGrid::cell_size_mm() const { return cell_size_mm_; }

BoardPoint MazeGrid::origin_mm() const { return origin_mm_; }

std::uint8_t MazeGrid::walls(Cell cell) const {
  if (!is_in_grid(*this, cell)) {
    throw std::out_of_range("cell outside the maze");
  }
  return walls_[static_cast<std::size_t>(cell.row) * static_cast<std::size_t>(cols_) +
                static_cast<std::size_t>(cell.col)];
}

double MazeGrid::wall_thickness_mm() const { return wall_thickness_mm_; }

double MazeGrid::wall_height_mm() const { return wall_height_mm_; }

std::optional<Cell> MazeGrid::start_cell() const { return start_cell_; }

Cell MazeGrid::exit_cell() const { return exit_cell_; }

BoardPoint MazeGrid::exit_mm() const { return exit_mm_; }

double MazeGrid::exit_radius_mm() const { return exit_radius_mm_; }

double MazeGrid::ball_diameter_mm() const { return ball_diameter_mm_; }

}  // namespace ondos
