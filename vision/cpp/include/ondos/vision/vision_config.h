// The Vision configuration file (C.5, vision/vision_config.py): plate size, ArUco markers and camera settings. The
// hardware numbers live in vision/config/vision_config.json, not in the code, so another plate or camera only needs a
// different file. Same names and fields as in Python.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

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

// Contents of the Vision configuration file. camera_index is set at start (bus fix 6).
struct VisionConfig {
  double plate_width_mm = 0.0;
  double plate_height_mm = 0.0;
  std::string marker_dictionary;
  double marker_size_mm = 0.0;
  std::vector<MarkerConfig> markers;  // kMarkerCount markers with different IDs
  int camera_index = 0;
  int frame_width_px = 0;
  int frame_height_px = 0;
  double camera_fps_hz = 0.0;
  MazeGridConfig maze_grid;
};

// Reads and checks the configuration file. Throws ConfigError (config_file.h) on a missing file, a missing, unknown or
// wrong field, or markers that are not kMarkerCount markers with different IDs.
VisionConfig load_vision_config(const std::filesystem::path& path);

}  // namespace ondos::vision
