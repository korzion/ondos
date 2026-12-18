// Layout of a recorded clip folder (FrameGrabber record mode and clip playback, C.5), as in vision/clip_format.py.
//
// A clip folder holds the video and the laptop arrival time of every frame, so a test can play the frames back with
// the same gaps as when they were recorded. Clips recorded by the Python Vision play in the C++ Vision and the other
// way round.
#pragma once

#include <opencv2/videoio.hpp>
#include <string_view>

namespace ondos::vision {

inline constexpr std::string_view kClipVideoFileName = "video.avi";
// MJPG is written and read by OpenCV itself, without FFmpeg, on Windows and Linux (shared/cpp opencv_features_test).
inline constexpr char kClipVideoFourcc[] = "MJPG";
// The clip video is always written and read by OpenCV's own MJPEG AVI code. Without a backend, OpenCV tries the
// platform's first (Media Foundation on Windows), so Windows and Linux would decode the frames differently.
inline constexpr int kClipVideoBackend = cv::CAP_OPENCV_MJPEG;
inline constexpr std::string_view kClipArrivalTimesFileName = "arrival_times.csv";
inline constexpr std::string_view kClipFrameIndexColumn = "frame_index";
inline constexpr std::string_view kClipArrivalTimeColumn = "t_arrival_s";

}  // namespace ondos::vision
