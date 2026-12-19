// The plate and marker fields of a Vision configuration file, for the C tests until the VisionConfig of #300: the
// synthetic plate of vision/tests/synthetic_plate_config.json (#298) or the real plate of
// vision/config/vision_config.json. Only the fields camera_frame() and BoardCalibrator use; the file is not checked.
#pragma once

#include <fstream>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::tests {

struct PlateConfig {
  double plate_width_mm = 0.0;
  double plate_height_mm = 0.0;
  int frame_width_px = 0;
  int frame_height_px = 0;
  std::string marker_dictionary;
  double marker_size_mm = 0.0;
  std::vector<MarkerConfig> markers;
};

inline PlateConfig read_plate_config(const std::string& path) {
  std::ifstream input(path);
  const Json data = Json::parse(input);
  PlateConfig config;
  config.plate_width_mm = data.at("plate_width_mm");
  config.plate_height_mm = data.at("plate_height_mm");
  config.frame_width_px = data.at("frame_width_px");
  config.frame_height_px = data.at("frame_height_px");
  config.marker_dictionary = data.at("marker_dictionary");
  config.marker_size_mm = data.at("marker_size_mm");
  for (const auto& marker : data.at("markers")) {
    config.markers.push_back({marker.at("id"), marker.at("centre_x_mm"), marker.at("centre_y_mm")});
  }
  return config;
}

inline const PlateConfig& synthetic_plate_config() {
  static const PlateConfig config = read_plate_config(ONDOS_SYNTHETIC_PLATE_CONFIG);
  return config;
}

}  // namespace ondos::vision::tests
