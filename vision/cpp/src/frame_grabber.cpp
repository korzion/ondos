#include "ondos/vision/frame_grabber.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <utility>

#include "ondos/clock.h"

namespace ondos::vision {
namespace {

// Rounded up to the timer's millisecond, so a clip frame is never given before its arrival time (frame_age_ms >= 0).
std::chrono::milliseconds delay_until(double t_s) {
  const double wait_s = std::max(0.0, t_s - now_s());
  return std::chrono::ceil<std::chrono::milliseconds>(std::chrono::duration<double>(wait_s));
}

}  // namespace

FrameGrabber::FrameGrabber(EventLoop& loop, const CameraSettings& settings, FrameHandler on_frame,
                           CameraOpener open_camera, bool is_opening_threaded)
    : loop_(loop),
      settings_(settings),
      on_frame_(std::move(on_frame)),
      open_camera_(std::move(open_camera)),
      is_opening_threaded_(is_opening_threaded),
      camera_frames_(loop, [this](CameraFrame camera_frame) { give_camera_frame(std::move(camera_frame)); }) {}

FrameGrabber::~FrameGrabber() { close(); }

void FrameGrabber::open(int camera_index, OpenedHandler on_opened) {
  close_source();
  const std::uint64_t source_number = source_number_;
  auto offer_frame = [this, source_number](cv::Mat frame, double t_arrival_s) {
    camera_frames_.offer(CameraFrame{std::move(frame), t_arrival_s, source_number});
  };
  if (is_opening_threaded_) {
    camera_reader_ = std::make_unique<CameraReader>(
        [this, camera_index] { return open_camera_(camera_index, settings_); },
        [this, source_number, on_opened = std::move(on_opened)](bool is_open) {
          loop_.post([this, source_number, on_opened, is_open] {
            if (source_number == source_number_) {
              on_opened(is_open);
            }
          });
        },
        std::move(offer_frame));
    return;
  }
  // std::function needs a copyable lambda, so the camera is handed over through a shared pointer.
  const auto camera = std::make_shared<std::unique_ptr<Camera>>(open_camera_(camera_index, settings_));
  const bool is_open = *camera != nullptr;
  camera_reader_ =
      std::make_unique<CameraReader>([camera] { return std::move(*camera); }, [](bool) {}, std::move(offer_frame));
  on_opened(is_open);
}

bool FrameGrabber::open_clip(const std::filesystem::path& clip_dir) {
  close_source();
  try {
    clip_ = std::make_unique<ClipReader>(clip_dir);
  } catch (const ClipReadError& error) {
    std::clog << "vision: cannot open clip " << clip_dir.u8string() << ": " << error.what() << '\n';
    return false;
  }
  clip_start_s_ = now_s();
  schedule_clip_frame();
  return true;
}

void FrameGrabber::set_exposure(double exposure, double gain) {
  if (camera_reader_) {
    camera_reader_->set_exposure(exposure, gain);
  }
}

bool FrameGrabber::is_clip_finished() const { return clip_ && clip_->is_finished(); }

void FrameGrabber::start_recording(const std::filesystem::path& clip_dir) {
  stop_recording();
  recorder_ = std::make_unique<ClipWriter>(clip_dir, settings_.camera_fps_hz);
}

void FrameGrabber::stop_recording() { recorder_.reset(); }

void FrameGrabber::set_recording_paused(bool is_paused) { is_recording_paused_ = is_paused; }

void FrameGrabber::close() {
  close_source();
  stop_recording();
}

void FrameGrabber::close_source() {
  ++source_number_;  // a camera frame still waiting in the loop's queue is dropped
  camera_reader_.reset();
  if (clip_timer_) {
    loop_.cancel(*clip_timer_);
    clip_timer_.reset();
  }
  clip_.reset();
}

// The frame's arrival time is the playback start plus its recorded offset, so the gaps between frames are the same
// as when the clip was recorded.
void FrameGrabber::schedule_clip_frame() {
  if (clip_->is_finished()) {
    return;
  }
  const double t_arrival_s = clip_start_s_ + clip_->next_offset_s();
  clip_timer_ = loop_.call_after(delay_until(t_arrival_s), [this, t_arrival_s] { play_clip_frame(t_arrival_s); });
}

void FrameGrabber::play_clip_frame(double t_arrival_s) {
  clip_timer_.reset();
  std::optional<cv::Mat> frame = clip_->read_frame();
  if (!frame) {
    return;
  }
  schedule_clip_frame();  // before the handler, which may close the clip
  give(*frame, t_arrival_s);
}

void FrameGrabber::give_camera_frame(CameraFrame camera_frame) {
  if (camera_frame.source_number != source_number_) {
    return;
  }
  give(camera_frame.frame, camera_frame.t_arrival_s);
}

void FrameGrabber::give(const cv::Mat& frame, double t_arrival_s) {
  if (recorder_ && !is_recording_paused_) {
    recorder_->write(frame, t_arrival_s);
  }
  on_frame_(frame, t_arrival_s);
}

}  // namespace ondos::vision
