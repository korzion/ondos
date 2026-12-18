#include "aruco_dictionary.h"

#include <map>
#include <stdexcept>

namespace ondos::vision {

cv::aruco::Dictionary aruco_dictionary(const std::string& name) {
  using cv::aruco::PredefinedDictionaryType;
  static const std::map<std::string, PredefinedDictionaryType> kDictionaries{
      {"DICT_4X4_50", cv::aruco::DICT_4X4_50},       {"DICT_4X4_100", cv::aruco::DICT_4X4_100},
      {"DICT_4X4_250", cv::aruco::DICT_4X4_250},     {"DICT_4X4_1000", cv::aruco::DICT_4X4_1000},
      {"DICT_5X5_50", cv::aruco::DICT_5X5_50},       {"DICT_5X5_100", cv::aruco::DICT_5X5_100},
      {"DICT_5X5_250", cv::aruco::DICT_5X5_250},     {"DICT_5X5_1000", cv::aruco::DICT_5X5_1000},
      {"DICT_6X6_50", cv::aruco::DICT_6X6_50},       {"DICT_6X6_100", cv::aruco::DICT_6X6_100},
      {"DICT_6X6_250", cv::aruco::DICT_6X6_250},     {"DICT_6X6_1000", cv::aruco::DICT_6X6_1000},
      {"DICT_7X7_50", cv::aruco::DICT_7X7_50},       {"DICT_7X7_100", cv::aruco::DICT_7X7_100},
      {"DICT_7X7_250", cv::aruco::DICT_7X7_250},     {"DICT_7X7_1000", cv::aruco::DICT_7X7_1000},
      {"DICT_ARUCO_ORIGINAL", cv::aruco::DICT_ARUCO_ORIGINAL},
  };
  const auto found = kDictionaries.find(name);
  if (found == kDictionaries.end()) {
    throw std::invalid_argument("marker_dictionary " + name + " is not an ArUco dictionary of OpenCV");
  }
  return cv::aruco::getPredefinedDictionary(found->second);
}

}  // namespace ondos::vision
