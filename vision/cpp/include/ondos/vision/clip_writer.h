// ClipWriter: FrameGrabber's record mode (C.5), as vision/clip_writer.py.
#pragma once

#include <filesystem>
#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include <stdexcept>

namespace ondos::vision {

// The folder already holds a clip: a recording never overwrites one.
class ClipExistsError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The clip files cannot be created or written.
class ClipWriteError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Saves frames and their arrival times to a clip folder (clip_format.h), so tests can play them back.
class ClipWriter {
 public:
  // Creates the folder if needed. Throws ClipExistsError when it already holds a video, ClipWriteError when the
  // arrival-times file cannot be created.
  ClipWriter(const std::filesystem::path& clip_dir, double fps_hz);
  ~ClipWriter();
  ClipWriter(const ClipWriter&) = delete;
  ClipWriter& operator=(const ClipWriter&) = delete;
  ClipWriter(ClipWriter&&) = delete;
  ClipWriter& operator=(ClipWriter&&) = delete;

  // The video is opened with the first frame, which gives the frame size; a 3-channel frame makes a colour video.
  // Throws ClipWriteError when the video cannot be opened.
  void write(const cv::Mat& frame, double t_arrival_s);

  // Finishes both files; write() must not be called after it.
  void close();

 private:
  void open_video(const cv::Mat& frame);

  std::filesystem::path video_path_;
  double fps_hz_;
  cv::VideoWriter video_;
  std::ofstream arrival_times_;
  int frame_count_ = 0;
};

}  // namespace ondos::vision
