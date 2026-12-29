// CameraSearch of C · Vision (#444): which camera to open, and when. At the start only camera_index is tried. A camera
// that is lost may come back with another index, and its old index may now be another camera (the laptop's webcam), so
// after a loss Vision tries the cameras one after another until one shows the 4 markers of the plate.
//
// Only the decisions: VisionNode opens the cameras and looks for the markers. Every time is the laptop clock in s.
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

namespace ondos::vision {

constexpr double kCameraRetryPeriodS = 1.0;  // the next try after a camera that could not be opened (C.8)
// ASSUMPTION (#309): C.8 does not say how long the first frame of an opened camera may take. A USB camera can need more
// than kCameraRetryPeriodS to start; opened again before that, it would never give a frame. STARTING VALUE.
constexpr double kFirstFrameTimeoutS = 5.0;
// ASSUMPTION (#444): "a few seconds" from the first frame of a camera to its first frame with all 4 markers; then the
// next camera is tried. STARTING VALUE.
constexpr double kMarkerSearchTimeoutS = 3.0;
// ASSUMPTION (#444): OpenCV cannot list the cameras, so a search tries the indexes 0 to 3.
constexpr int kSearchedCameraCount = 4;

class CameraSearch {
 public:
  explicit CameraSearch(int camera_index);

  // True from the loss of a camera that worked until a camera shows the markers. No frame may be used meanwhile.
  [[nodiscard]] bool is_searching() const;

  // While no frames come: the camera to open now, or empty when it is not time yet. After an index was given, the
  // result of the opening must follow with opening_ended().
  std::optional<int> camera_to_open(double now_s);
  void opening_ended(bool is_open, double now_s);

  // A frame that is used, outside a search: from now on a loss of the camera starts a search.
  void frame_used();
  // A frame during a search. True when it shows all markers: the search is over and the frame may be used.
  bool candidate_frame(bool has_all_markers, double now_s);

 private:
  void start_search();
  [[nodiscard]] int camera_index() const;

  std::vector<int> candidates_;    // the camera that worked last, then the others
  std::size_t candidate_ = 0;      // the one that is tried now
  bool is_searching_ = false;
  bool has_worked_ = false;        // a frame of the camera was used
  bool is_opening_ = false;
  bool has_candidate_frame_ = false;
  bool is_candidate_tried_ = false;
  double next_try_s_ = 0.0;
};

}  // namespace ondos::vision
