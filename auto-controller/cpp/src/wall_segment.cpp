#include "ondos/auto_controller/wall_segment.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>

namespace ondos::auto_controller {
namespace {

constexpr double kWallKeyScale = 1000.0;  // walls closer than 0.001 mm are the same wall

using WallKey = std::tuple<bool, long long, long long>;

WallKey key_of(const WallSegment& wall) {
  return {wall.is_along_x, std::llround(wall.centre_x_mm * kWallKeyScale),
          std::llround(wall.centre_y_mm * kWallKeyScale)};
}

struct Side {
  std::uint8_t bit;
  double offset_x_cells;  // offset of the edge centre from the cell centre, in half cells
  double offset_y_cells;
};

// N, E, S, W: the order of the wall bits (IF-04).
constexpr std::array<Side, 4> kSides = {{
    {kWallNorth, 0.0, 1.0},
    {kWallEast, 1.0, 0.0},
    {kWallSouth, 0.0, -1.0},
    {kWallWest, -1.0, 0.0},
}};

}  // namespace

std::vector<WallSegment> wall_segments(const MazeGrid& maze) {
  std::vector<WallSegment> segments;
  std::map<WallKey, std::size_t> index_of;
  const double half_cell_mm = maze.cell_size_mm() / 2.0;
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const Cell cell{row, col};
      const std::uint8_t flags = maze.walls(cell);
      const BoardPoint centre_mm = maze.cell_centre_mm(cell);
      for (const Side& side : kSides) {
        if ((flags & side.bit) == 0) {
          continue;
        }
        const WallSegment wall{side.bit == kWallNorth || side.bit == kWallSouth,
                               centre_mm.x_mm + side.offset_x_cells * half_cell_mm,
                               centre_mm.y_mm + side.offset_y_cells * half_cell_mm};
        // The same wall seen from the neighbouring cell keeps its first place in the list.
        const auto [found, is_new] = index_of.emplace(key_of(wall), segments.size());
        if (is_new) {
          segments.push_back(wall);
        } else {
          segments[found->second] = wall;
        }
      }
    }
  }
  return segments;
}

}  // namespace ondos::auto_controller
