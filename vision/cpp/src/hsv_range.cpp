#include "ondos/vision/hsv_range.h"

#include <cstddef>
#include <opencv2/imgproc.hpp>

namespace ondos::vision {
namespace {

constexpr unsigned char kMaxHue = 179;  // OpenCV hue runs 0-179; red lies on both ends
constexpr int kHue = 0;
constexpr int kSaturation = 1;
constexpr int kValue = 2;

}  // namespace

cv::Vec3b colour_of(const VisionVariables& variables, const ColourVariables& names) {
  const auto channel = [&](std::size_t index) {
    return static_cast<unsigned char>(variables.get(names[index]).get<int>());
  };
  return {channel(0), channel(1), channel(2)};
}

cv::Mat in_hsv_range(const cv::Mat& hsv, const cv::Vec3b& lowest_hsv, const cv::Vec3b& highest_hsv) {
  cv::Mat mask;
  if (lowest_hsv[kHue] <= highest_hsv[kHue]) {
    cv::inRange(hsv, lowest_hsv, highest_hsv, mask);
    return mask;
  }
  const cv::Vec3b up_to_top_hue(kMaxHue, highest_hsv[kSaturation], highest_hsv[kValue]);
  const cv::Vec3b from_zero_hue(0, lowest_hsv[kSaturation], lowest_hsv[kValue]);
  cv::Mat past_zero;
  cv::inRange(hsv, lowest_hsv, up_to_top_hue, mask);
  cv::inRange(hsv, from_zero_hue, highest_hsv, past_zero);
  return mask | past_zero;
}

}  // namespace ondos::vision
