// The plate of the synthetic test frames, read from vision/tests/synthetic_plate_config.json for the tests of the
// test helpers (#298). Only the fields camera_frame() uses; the whole configuration is VisionConfig (#300).
#pragma once

#include <fstream>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::tests {

struct SyntheticPlateConfig {
  int frame_width_px = 0;
  int frame_height_px = 0;
  std::string marker_dictionary;
  double marker_size_mm = 0.0;
  std::vector<MarkerConfig> markers;
};

inline const SyntheticPlateConfig& synthetic_plate_config() {
  static const SyntheticPlateConfig config = [] {
    std::ifstream input(ONDOS_SYNTHETIC_PLATE_CONFIG);
    const Json data = Json::parse(input);
    SyntheticPlateConfig c;
    c.frame_width_px = data.at("frame_width_px");
    c.frame_height_px = data.at("frame_height_px");
    c.marker_dictionary = data.at("marker_dictionary");
    c.marker_size_mm = data.at("marker_size_mm");
    for (const auto& marker : data.at("markers")) {
      c.markers.push_back({marker.at("id"), marker.at("centre_x_mm"), marker.at("centre_y_mm")});
    }
    return c;
  }();
  return config;
}

}  // namespace ondos::vision::tests
