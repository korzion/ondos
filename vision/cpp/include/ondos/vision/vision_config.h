// Parts of the Vision configuration (vision/vision_config.py) that the C test helpers (#298) and BoardCalibrator (#301)
// need already: the marker count, one ArUco marker and the maze grid. Same names and fields as in Python. The
// VisionConfig of #300 holds them as its fields.
#pragma once

namespace ondos::vision {

constexpr int kMarkerCount = 4;  // one ArUco marker on each corner of every maze plate (C.4)

// One ArUco marker: its ID and the centre of the marker in the board frame (D4).
struct MarkerConfig {
  int marker_id = 0;
  double centre_x_mm = 0.0;
  double centre_y_mm = 0.0;
};

// The grid of the maze plate, the same for every layout: what a scan cannot see but must report (IF-04).
// ASSUMPTION (#48): the design document puts the grid only in the maze files; it is in the Vision configuration too,
// so that a layout that matches no file can still be published.
struct MazeGridConfig {
  int rows = 0;
  int cols = 0;
  double cell_size_mm = 0.0;
  double origin_x_mm = 0.0;  // board-frame corner of cell {0, 0} (IF-04)
  double origin_y_mm = 0.0;
  double wall_thickness_mm = 0.0;
  double wall_height_mm = 0.0;
  double exit_marker_side_mm = 0.0;  // the exit marker is a square
};

}  // namespace ondos::vision
