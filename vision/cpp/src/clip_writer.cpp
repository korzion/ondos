#include "ondos/vision/clip_writer.h"

#include <cstdio>
#include <string>

#include "ondos/vision/clip_format.h"

namespace ondos::vision {
namespace {

// The arrival-times file is written as Python's csv module writes it (vision/clip_writer.py): "\r\n" after every row
// and the time with 6 decimals, so both versions write the same bytes. Binary mode keeps "\r\n" as it is on Windows.
constexpr const char* kRowEnd = "\r\n";
constexpr std::size_t kNumberTextSize = 64;

std::string arrival_time_text(double t_arrival_s) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%.6f", t_arrival_s);
  return text;
}

}  // namespace

ClipWriter::ClipWriter(const std::filesystem::path& clip_dir, double fps_hz)
    : video_path_(clip_dir / kClipVideoFileName), fps_hz_(fps_hz) {
  if (std::filesystem::exists(video_path_)) {
    throw ClipExistsError(clip_dir.u8string() + " already holds a clip; choose another folder");
  }
  std::filesystem::create_directories(clip_dir);
  const std::filesystem::path arrival_times_path = clip_dir / kClipArrivalTimesFileName;
  arrival_times_.open(arrival_times_path, std::ios::binary);
  if (!arrival_times_) {
    throw ClipWriteError("cannot write " + arrival_times_path.u8string());
  }
  arrival_times_ << kClipFrameIndexColumn << ',' << kClipArrivalTimeColumn << kRowEnd;
}

ClipWriter::~ClipWriter() { close(); }

void ClipWriter::write(const cv::Mat& frame, double t_arrival_s) {
  if (!video_.isOpened()) {
    open_video(frame);
  }
  video_.write(frame);
  arrival_times_ << frame_count_ << ',' << arrival_time_text(t_arrival_s) << kRowEnd;
  ++frame_count_;
}

void ClipWriter::close() {
  video_.release();
  if (arrival_times_.is_open()) {
    arrival_times_.close();
  }
}

void ClipWriter::open_video(const cv::Mat& frame) {
  const bool is_color = frame.channels() == 3;
  const int fourcc =
      cv::VideoWriter::fourcc(kClipVideoFourcc[0], kClipVideoFourcc[1], kClipVideoFourcc[2], kClipVideoFourcc[3]);
  video_.open(video_path_.string(), kClipVideoBackend, fourcc, fps_hz_, frame.size(), is_color);
  if (!video_.isOpened()) {
    throw ClipWriteError("cannot write " + video_path_.u8string());
  }
}

}  // namespace ondos::vision
