#include "ondos/vision/camera_search.h"

namespace ondos::vision {
namespace {

// The camera that worked last comes first: most often it keeps its index.
std::vector<int> candidates_from(int first_index) {
  std::vector<int> candidates{first_index};
  for (int index = 0; index < kSearchedCameraCount; ++index) {
    if (index != first_index) {
      candidates.push_back(index);
    }
  }
  return candidates;
}

}  // namespace

CameraSearch::CameraSearch(int camera_index) : candidates_(candidates_from(camera_index)) {}

bool CameraSearch::is_searching() const { return is_searching_; }

std::optional<int> CameraSearch::camera_to_open(double now_s) {
  if (is_opening_) {
    return std::nullopt;
  }
  if (has_worked_ && !is_searching_) {
    start_search();
  } else if (now_s < next_try_s_) {
    return std::nullopt;
  }
  if (is_searching_ && is_candidate_tried_) {
    candidate_ = (candidate_ + 1) % candidates_.size();
  }
  is_candidate_tried_ = true;
  has_candidate_frame_ = false;
  is_opening_ = true;
  return camera_index();
}

// Counted from the end of the opening: it can take longer than kCameraRetryPeriodS (5 s with DirectShow), and counted
// from its start the camera would be opened again before its first frame, without end.
void CameraSearch::opening_ended(bool is_open, double now_s) {
  is_opening_ = false;
  next_try_s_ = now_s + (is_open ? kFirstFrameTimeoutS : kCameraRetryPeriodS);
}

void CameraSearch::frame_used() { has_worked_ = true; }

bool CameraSearch::candidate_frame(bool has_all_markers, double now_s) {
  if (has_all_markers) {
    is_searching_ = false;
    candidates_ = candidates_from(camera_index());
    candidate_ = 0;
    return true;
  }
  if (!has_candidate_frame_) {
    has_candidate_frame_ = true;
    next_try_s_ = now_s + kMarkerSearchTimeoutS;
  }
  return false;
}

void CameraSearch::start_search() {
  is_searching_ = true;
  is_candidate_tried_ = false;
}

int CameraSearch::camera_index() const { return candidates_[candidate_]; }

}  // namespace ondos::vision
