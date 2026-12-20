// ClipReader: the frames and arrival times of a recorded clip folder (clip_format.h), as vision/clip_reader.py reads
// them. Playing them back with the recorded gaps is FrameGrabber's job: it does that with event-loop timers, where
// Python waited in the read.
#pragma once

#include <cstddef>
#include <filesystem>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ondos::vision {

// The clip folder cannot be read: a missing file, no t_arrival_s column, or a time that is not a number.
class ClipReadError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class ClipReader {
 public:
  // Reads the arrival times and opens the video; throws ClipReadError.
  explicit ClipReader(const std::filesystem::path& clip_dir);

  // The next frame, or nothing at the end of the clip. A video with fewer frames than the arrival-times file ends
  // the clip there.
  std::optional<cv::Mat> read_frame();

  [[nodiscard]] bool is_finished() const;

  // Time of the next frame after the first frame, as recorded. Only while the clip is not finished.
  [[nodiscard]] double next_offset_s() const;

 private:
  std::vector<double> arrival_times_s_;
  cv::VideoCapture video_;
  std::size_t next_index_ = 0;
};

}  // namespace ondos::vision
