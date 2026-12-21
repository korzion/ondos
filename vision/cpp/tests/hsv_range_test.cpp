// Unit tests of in_hsv_range (#303): a plain HSV range and a hue range that wraps through 179 to 0 (red), as
// vision/tests/test_hsv_range.py.
#include <gtest/gtest.h>

#include <opencv2/core.hpp>
#include <vector>

#include "ondos/vision/hsv_range.h"

namespace ondos::vision {
namespace {

const cv::Vec3b kRedLowest(165, 120, 50);  // ball_h_min above ball_h_max: the hue wraps
const cv::Vec3b kRedHighest(10, 255, 255);

struct HueCase {
  unsigned char hue = 0;
  bool is_inside = false;
};

bool is_inside(const cv::Vec3b& hsv, const cv::Vec3b& lowest, const cv::Vec3b& highest) {
  const cv::Mat pixel(1, 1, CV_8UC3, cv::Scalar(hsv[0], hsv[1], hsv[2]));
  return in_hsv_range(pixel, lowest, highest).at<unsigned char>(0, 0) != 0;
}

TEST(HsvRange, PlainRange) {
  const cv::Vec3b lowest(5, 100, 100);
  const cv::Vec3b highest(25, 255, 255);
  const std::vector<HueCase> cases{{4, false}, {5, true}, {15, true}, {25, true}, {26, false}};
  for (const HueCase& hue_case : cases) {
    EXPECT_EQ(is_inside({hue_case.hue, 200, 200}, lowest, highest), hue_case.is_inside) << "hue " << +hue_case.hue;
  }
}

TEST(HsvRange, WrappingHueRangeCoversBothEnds) {
  const std::vector<HueCase> cases{{165, true}, {170, true}, {179, true},  {0, true},   {5, true},
                                   {10, true},  {11, false}, {100, false}, {164, false}};
  for (const HueCase& hue_case : cases) {
    EXPECT_EQ(is_inside({hue_case.hue, 200, 200}, kRedLowest, kRedHighest), hue_case.is_inside)
        << "hue " << +hue_case.hue;
  }
}

TEST(HsvRange, WrappingRangeKeepsTheSaturationAndValueLimits) {
  // Too little saturation, then too little value, each below hue 179 and past hue 0.
  const std::vector<cv::Vec3b> outside{{176, 100, 200}, {3, 100, 200}, {176, 200, 40}, {3, 200, 40}};
  for (const cv::Vec3b& hsv : outside) {
    EXPECT_FALSE(is_inside(hsv, kRedLowest, kRedHighest)) << +hsv[0] << ", " << +hsv[1] << ", " << +hsv[2];
  }
}

TEST(HsvRange, ASingleHueIsAPlainRange) {
  const cv::Vec3b lowest(60, 0, 0);
  const cv::Vec3b highest(60, 255, 255);
  EXPECT_TRUE(is_inside({60, 200, 200}, lowest, highest));
  EXPECT_FALSE(is_inside({61, 200, 200}, lowest, highest));
}

}  // namespace
}  // namespace ondos::vision
