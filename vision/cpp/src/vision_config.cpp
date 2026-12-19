#include "ondos/vision/vision_config.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <string>

#include "ondos/json.h"
#include "ondos/vision/config_file.h"

namespace ondos::vision {
namespace {

const std::set<std::string> kConfigFields = {
    "plate_width_mm", "plate_height_mm", "marker_dictionary", "marker_size_mm", "markers",
    "camera_index",   "frame_width_px",  "frame_height_px",   "camera_fps_hz",  "maze_grid",
};
const std::set<std::string> kMarkerFields = {"id", "centre_x_mm", "centre_y_mm"};
const std::set<std::string> kMazeGridFields = {
    "rows",           "cols", "cell_size_mm", "origin_x_mm", "origin_y_mm", "wall_thickness_mm", "wall_height_mm",
    "exit_marker_side_mm",
};

std::string got(const Json& value) { return ", got " + value.dump(); }

double number(const Json& data, const std::string& key) {
  const Json& value = data.at(key);
  if (!value.is_number()) {  // false for true and false, unlike Python's int
    throw ConfigError(key + " must be a number" + got(value));
  }
  return value.get<double>();
}

double positive_number(const Json& data, const std::string& key) {
  const double value = number(data, key);
  if (value <= 0) {
    throw ConfigError(key + " must be > 0" + got(data.at(key)));
  }
  return value;
}

bool is_non_negative_int(const Json& value) {
  constexpr auto kIntMax = static_cast<std::uint64_t>(std::numeric_limits<int>::max());
  if (value.is_number_unsigned()) {
    return value.get<std::uint64_t>() <= kIntMax;
  }
  if (value.is_number_integer()) {
    const std::int64_t whole = value.get<std::int64_t>();
    return whole >= 0 && static_cast<std::uint64_t>(whole) <= kIntMax;
  }
  return false;
}

int non_negative_int(const Json& data, const std::string& key) {
  const Json& value = data.at(key);
  if (!is_non_negative_int(value)) {
    throw ConfigError(key + " must be an integer >= 0" + got(value));
  }
  return value.get<int>();
}

int positive_int(const Json& data, const std::string& key) {
  const int value = non_negative_int(data, key);
  if (value == 0) {
    throw ConfigError(key + " must be > 0" + got(data.at(key)));
  }
  return value;
}

std::string non_empty_string(const Json& data, const std::string& key) {
  const Json& value = data.at(key);
  if (!value.is_string() || value.get_ref<const std::string&>().empty()) {
    throw ConfigError(key + " must be a non-empty string" + got(value));
  }
  return value.get<std::string>();
}

MazeGridConfig maze_grid(const Json& entry) {
  if (!entry.is_object()) {
    throw ConfigError("maze_grid must be a JSON object");
  }
  check_fields(entry, kMazeGridFields, "maze_grid");
  MazeGridConfig grid;
  grid.rows = positive_int(entry, "rows");
  grid.cols = positive_int(entry, "cols");
  grid.cell_size_mm = positive_number(entry, "cell_size_mm");
  grid.origin_x_mm = number(entry, "origin_x_mm");
  grid.origin_y_mm = number(entry, "origin_y_mm");
  grid.wall_thickness_mm = positive_number(entry, "wall_thickness_mm");
  grid.wall_height_mm = positive_number(entry, "wall_height_mm");
  grid.exit_marker_side_mm = positive_number(entry, "exit_marker_side_mm");
  return grid;
}

MarkerConfig marker(const Json& entry) {
  if (!entry.is_object()) {
    throw ConfigError("every marker must be a JSON object");
  }
  check_fields(entry, kMarkerFields, "marker");
  MarkerConfig config;
  config.marker_id = non_negative_int(entry, "id");
  config.centre_x_mm = number(entry, "centre_x_mm");
  config.centre_y_mm = number(entry, "centre_y_mm");
  return config;
}

std::vector<MarkerConfig> markers(const Json& entries) {
  if (!entries.is_array() || entries.size() != static_cast<std::size_t>(kMarkerCount)) {
    throw ConfigError("markers must be a list of " + std::to_string(kMarkerCount) + " markers");
  }
  std::vector<MarkerConfig> result;
  std::set<int> marker_ids;
  for (const Json& entry : entries) {
    result.push_back(marker(entry));
    marker_ids.insert(result.back().marker_id);
  }
  if (marker_ids.size() != result.size()) {
    throw ConfigError("marker IDs must be unique");
  }
  return result;
}

}  // namespace

VisionConfig load_vision_config(const std::filesystem::path& path) {
  const Json data = read_json_object(path);
  check_fields(data, kConfigFields, path.u8string());
  // The fields are read in the order of Python's load_vision_config, so the first wrong field is the same one.
  VisionConfig config;
  config.plate_width_mm = positive_number(data, "plate_width_mm");
  config.plate_height_mm = positive_number(data, "plate_height_mm");
  config.marker_dictionary = non_empty_string(data, "marker_dictionary");
  config.marker_size_mm = positive_number(data, "marker_size_mm");
  config.markers = markers(data.at("markers"));
  config.camera_index = non_negative_int(data, "camera_index");
  config.frame_width_px = positive_int(data, "frame_width_px");
  config.frame_height_px = positive_int(data, "frame_height_px");
  config.camera_fps_hz = positive_number(data, "camera_fps_hz");
  config.maze_grid = maze_grid(data.at("maze_grid"));
  return config;
}

}  // namespace ondos::vision
