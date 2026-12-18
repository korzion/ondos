// MazeGrid (C.5): a maze file of shared/mazes/ (IF-04) as an immutable object. Body: C (PORTING.md section 5).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/json.h"

namespace ondos {

// Wall bit flags of a cell (IF-04).
constexpr std::uint8_t kWallNorth = 1;  // +y side
constexpr std::uint8_t kWallEast = 2;   // +x side
constexpr std::uint8_t kWallSouth = 4;  // -y side
constexpr std::uint8_t kWallWest = 8;   // -x side

class MazeGrid {
 public:
  // Throw std::runtime_error when the file or JSON is not a maze file (maze_file.schema.json).
  static MazeGrid load(const std::filesystem::path& path);
  static MazeGrid from_json(const Json& maze_file);

  [[nodiscard]] Json to_json() const;
  void save(const std::filesystem::path& path) const;

  // Closed borders, agreeing neighbour flags, start and exit in place.
  [[nodiscard]] bool validate() const;

  [[nodiscard]] BoardPoint cell_centre_mm(Cell cell) const;
  [[nodiscard]] std::optional<Cell> cell_of(BoardPoint point) const;

  // Far row on top: # wall, . open, x start cell, E exit cell.
  [[nodiscard]] std::string to_ascii() const;

  [[nodiscard]] const std::string& maze_id() const;
  [[nodiscard]] int rows() const;
  [[nodiscard]] int cols() const;
  [[nodiscard]] double cell_size_mm() const;
  [[nodiscard]] BoardPoint origin_mm() const;
  [[nodiscard]] std::uint8_t walls(Cell cell) const;
  [[nodiscard]] double wall_thickness_mm() const;
  [[nodiscard]] double wall_height_mm() const;
  [[nodiscard]] std::optional<Cell> start_cell() const;
  [[nodiscard]] Cell exit_cell() const;
  [[nodiscard]] BoardPoint exit_mm() const;
  [[nodiscard]] double exit_radius_mm() const;
  [[nodiscard]] double ball_diameter_mm() const;

 private:
  MazeGrid() = default;

  std::string maze_id_;
  int rows_ = 0;
  int cols_ = 0;
  double cell_size_mm_ = 0.0;
  BoardPoint origin_mm_;
  std::vector<std::uint8_t> walls_;  // row-major, rows_ x cols_
  double wall_thickness_mm_ = 0.0;
  double wall_height_mm_ = 0.0;
  std::optional<Cell> start_cell_;
  Cell exit_cell_;
  BoardPoint exit_mm_;
  double exit_radius_mm_ = 0.0;
  double ball_diameter_mm_ = 0.0;
};

}  // namespace ondos
