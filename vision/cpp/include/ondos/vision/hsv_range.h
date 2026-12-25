// The HSV colour range of the C.7 colour variables (ball_*, exit_*), shared by BallTracker and MazeReader.
#pragma once

#include <array>
#include <opencv2/core.hpp>
#include <string_view>

#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// The names of three colour variables of C.7: hue, saturation, value.
using ColourVariables = std::array<std::string_view, 3>;

// The (H, S, V) of three colour variables; their ranges (C.7) keep every value inside one byte.
cv::Vec3b colour_of(const VisionVariables& variables, const ColourVariables& names);

// Mask (255 inside, 0 outside) of the pixels of an HSV image (OpenCV units: H 0-179, S and V 0-255) between the lowest
// and the highest (H, S, V).
// ASSUMPTION (#48): a lowest hue above the highest hue is a range that wraps through 179 to 0, as red does
// (ball_h_min 165, ball_h_max 10). Saturation and value never wrap.
cv::Mat in_hsv_range(const cv::Mat& hsv, const cv::Vec3b& lowest_hsv, const cv::Vec3b& highest_hsv);

}  // namespace ondos::vision
