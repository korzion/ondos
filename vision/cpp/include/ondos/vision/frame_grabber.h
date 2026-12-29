// FrameGrabber of C · Vision (design document C.5): frames from the USB camera or from a recorded clip; in record
// mode it also saves every frame with its arrival time, so tests can play it back. As vision/frame_grabber.py, with
// one change for the event loop (IF-03, PORTING.md section 4):
//
// ASSUMPTION (#299): frames are handed to a callback in the loop thread instead of being pulled with read(), as the
// design document's C.5 interface still says. The camera is read in a helper thread and only the newest frame waits
// for the loop (LatestOnly); a clip is played on the loop's timers with the recorded gaps, without a thread, so a
// test on the fakes' virtual clock gets the same frames and times on every run.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <opencv2/core.hpp>
#include <optional>

#include "ondos/event_loop.h"
#include "ondos/latest_only.h"
#include "ondos/vision/camera.h"
#include "ondos/vision/camera_reader.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/usb_camera.h"

namespace ondos::vision {

// Must live as long as the loop may still run its tasks (LatestOnly).
class FrameGrabber {
 public:
  // Runs in the loop thread with each frame and its laptop arrival time; no frame is given when none came.
  using FrameHandler = std::function<void(const cv::Mat& frame, double t_arrival_s)>;

  // Runs in the loop thread once the opening of a camera has ended, before its first frame.
  using OpenedHandler = std::function<void(bool is_open)>;

  // is_opening_threaded: false opens the camera in the loop instead of in the helper thread, for tests on the fakes'
  // virtual clock (shared/cpp fakes.h: threads do not follow it).
  FrameGrabber(EventLoop& loop, const CameraSettings& settings, FrameHandler on_frame,
               CameraOpener open_camera = open_usb_camera, bool is_opening_threaded = true);
  ~FrameGrabber();
  FrameGrabber(const FrameGrabber&) = delete;
  FrameGrabber& operator=(const FrameGrabber&) = delete;
  FrameGrabber(FrameGrabber&&) = delete;
  FrameGrabber& operator=(FrameGrabber&&) = delete;

  // Opens a USB camera (the previous source is closed) without waiting for it; on_opened gets the result, unless the
  // source is closed before.
  void open(int camera_index, OpenedHandler on_opened);

  // Plays a recorded clip folder instead of the camera, starting now; false if it cannot be read.
  bool open_clip(const std::filesystem::path& clip_dir);

  // Locks the camera exposure and gain (raw OpenCV values); no effect on a clip.
  void set_exposure(double exposure, double gain);

  // True once the last frame of the clip has been given (also inside the handler of that frame).
  [[nodiscard]] bool is_clip_finished() const;

  // Record mode: saves every frame given from now on to clip_dir. Throws ClipExistsError when clip_dir holds a clip.
  void start_recording(const std::filesystem::path& clip_dir);
  void stop_recording();
  // While paused, frames are given but not saved (the frames of a camera that is not known to be ours, #444).
  void set_recording_paused(bool is_paused);

  // Closes the source and ends the recording.
  void close();

 private:
  struct CameraFrame {
    cv::Mat frame;
    double t_arrival_s = 0.0;
    std::uint64_t source_number = 0;  // a frame of a camera that has since been closed is not given
  };

  void close_source();
  void schedule_clip_frame();
  void play_clip_frame(double t_arrival_s);
  void give_camera_frame(CameraFrame camera_frame);
  void give(const cv::Mat& frame, double t_arrival_s);

  EventLoop& loop_;
  CameraSettings settings_;
  FrameHandler on_frame_;
  CameraOpener open_camera_;
  bool is_opening_threaded_;

  LatestOnly<CameraFrame> camera_frames_;
  std::uint64_t source_number_ = 0;
  std::unique_ptr<CameraReader> camera_reader_;

  std::unique_ptr<ClipReader> clip_;
  double clip_start_s_ = 0.0;
  std::optional<EventLoop::TimerId> clip_timer_;

  std::unique_ptr<ClipWriter> recorder_;
  bool is_recording_paused_ = false;
};

}  // namespace ondos::vision
