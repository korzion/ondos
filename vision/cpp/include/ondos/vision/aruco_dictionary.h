// The ArUco dictionary named in the Vision configuration (marker_dictionary, e.g. "DICT_4X4_50"), as Python's
// getattr(cv2.aruco, name), with the same 27 names as cv2.aruco of OpenCV 4.14.0. Used by the synthetic camera frames
// (#298) and by BoardCalibrator (#301).
#pragma once

#include <opencv2/objdetect/aruco_dictionary.hpp>
#include <string>

namespace ondos::vision {

// Throws std::invalid_argument for a name that is not one of OpenCV's predefined dictionaries.
cv::aruco::Dictionary aruco_dictionary(const std::string& name);

}  // namespace ondos::vision
