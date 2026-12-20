// EditDetector of C · Vision (design document C.5): decides whether a hand is in the playfield and when the maze is
// still again.
//
// It works on the small rectified copy of the frame (160 x 120, board plane) and does not scan the maze: it only says
// "hand", "markers hidden" or "still long enough, a rescan is due". EditMonitor runs it in its own thread and
// EditStateFlow turns what it sees into vision/edit_state (section 5.5).
//
// ASSUMPTIONS (the design document is frozen; see #50), as in vision/edit_detector.py:
// - update() returns an EditObservation (state, reason, is_rescan_due) instead of a bare state; the detector's own
//   flags are never published. mark_scanned() and observation() are additions to the C.5 table.
// - An occlusion also counts as an edit: a rescan is due after it, because walls could have changed unseen.
// - Start-up counts as the end of an edit: the detector starts as occluded / markers_hidden and a rescan is due once
//   the markers are seen and the playfield has been still for edit_clear_time_s.
// - A hand is a large bright blob; the black floor and thin white walls are not. A black glove is not seen.
// - set_maze() builds a static mask (exit marker and walls); the ball comes to update() as ball_mm. The ArUco marker
//   squares are always ignored: their white border shines like a hand under side light. A hand over a marker still
//   gives occluded through the marker count.
// - The first set_maze() (after a valid scan) drops the hand and the pending edit seen before it: before the first
//   maze the walls are not masked and look like a hand.
// - The ball size comes from the maze after set_maze() and from the ball_diameter_mm variable before it.
// - kMaxTiltDeg only widens the wall mask by the shift of a wall top when the plate is tilted (#50).
//
// The C.7 variables it uses come as EditSettings (#305): the frame loop hands over a copy with each frame, so the
// variables are never shared with the EditMonitor thread.
#pragma once

#include <functional>
#include <map>
#include <opencv2/core.hpp>
#include <optional>
#include <utility>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// STARTING VALUES, to be tuned on recorded play (C-T9) with the real camera and the black plate.
constexpr int kMotionLevel = 25;  // grey-level change between two checks that counts as movement
// Brighter than the floor: skin, a white sleeve, paper (a black glove is not seen). The printed plate's floor is dark
// grey, up to about 90 under side light (demo video, 2026-12-04), and a hand is about 150-200.
constexpr int kFloorMaxLevel = 130;
constexpr double kMarkerMaskMarginMm = 3.0;  // the white border around the printed marker (2.5 mm) and a little blur
constexpr double kStillMaxAreaMm2 = 20.0;    // less moving area than this counts as still
constexpr int kHandExitChecks = 2;           // checks in a row without a hand before hand_present ends
// Plate tilt limit (platform max_tilt_deg; A.7 example and the 10 deg wedge of C-T1); only widens the wall mask.
constexpr double kMaxTiltDeg = 10.0;
constexpr double kBallMaskFactor = 1.0;  // the ignored circle around the ball has this many ball diameters as radius

// The C.7 variables of the edit detection (shared/interfaces/variables.json). Fill it with edit_settings_from(): the
// zeros of a default EditSettings switch detection off.
struct EditSettings {
  bool edit_detection_enabled = false;
  int occluded_frames = 0;
  double edit_min_area_mm2 = 0.0;
  int edit_enter_frames = 0;
  double edit_clear_time_s = 0.0;
  double ball_diameter_mm = 0.0;
};

// The variables of the edit detection, taken from the values in use (C.7).
EditSettings edit_settings_from(const VisionVariables& variables);

// What the detector sees now. is_rescan_due: an edit was there and the playfield is still again.
struct EditObservation {
  msg::EditState state = msg::EditState::kOccluded;
  std::optional<msg::EditReason> reason;
  bool is_rescan_due = false;
};

// The areas of the last check of two frames, for tuning the starting values on recorded play.
struct EditCheck {
  double motion_mm2 = 0.0;      // moved since the previous check
  double bright_blob_mm2 = 0.0;  // brighter than the floor and large enough to be a hand
};

// Detects a large bright object (a hand) in the playfield and decides when it is still again.
class EditDetector {
 public:
  using Clock = std::function<double()>;  // seconds; in clip mode the time of the frame (PORTING.md section 13)

  // plate_size_mm: the plate that BoardCalibrator::rectify() returns; marker_corners_mm: the marker squares to ignore
  // (BoardCalibrator::marker_corners_mm()).
  EditDetector(const EditSettings& settings, cv::Size2d plate_size_mm, Clock clock,
               std::vector<MarkerCornersMm> marker_corners_mm = {});

  // The variables from now on (the variables can change at any time; the next update uses them).
  void set_settings(const EditSettings& settings);

  // The current result, also before the first frame (it is published at start-up).
  [[nodiscard]] EditObservation observation() const;
  // The areas of the last update(); empty when that update compared no frames (markers missing, the first frame
  // after an occlusion, detection off) and before the first one.
  [[nodiscard]] std::optional<EditCheck> last_check() const;

  // The maze of the last valid scan: its exit marker and walls are ignored from now on. The first maze drops a hand
  // and an edit seen before it; later mazes keep them, so an edit during a read_maze scan still asks for a rescan.
  void set_maze(const MazeGrid& maze);

  // Checks one rectified frame (grey or BGR); markers_found is BoardCalibrator's count for the same frame. The area
  // around ball_mm (the ball in the board frame, when known) is ignored.
  EditObservation update(const cv::Mat& frame, int markers_found, std::optional<BoardPoint> ball_mm = std::nullopt);

  // Called when a rescan starts, not when it ends: a hand that comes back during the scan opens a new edit that the
  // late end of the scan cannot clear; after a failed scan there is no rescan until the next edit (IF-04 flow, #50).
  void mark_scanned();

 private:
  void note_missing_markers();
  void check_playfield(const cv::Mat& previous, const cv::Mat& current, const cv::Mat& ignored);
  void update_hand(bool is_candidate);
  void update_stillness(bool is_still);
  [[nodiscard]] bool is_rescan_due() const;
  [[nodiscard]] double mm2_per_px(cv::Size size_px) const;
  [[nodiscard]] cv::Mat ignored_mask(cv::Size size_px, std::optional<BoardPoint> ball_mm);
  [[nodiscard]] const cv::Mat& static_mask(cv::Size size_px);
  void draw_walls(cv::Mat& mask, const MazeGrid& maze) const;
  void fill_marker(cv::Mat& mask, const MarkerCornersMm& corners_mm) const;
  void fill_circle(cv::Mat& mask, BoardPoint centre_mm, double radius_mm) const;
  [[nodiscard]] cv::Point to_pixel(cv::Size size_px, BoardPoint point_mm) const;
  void reset();

  EditSettings settings_;
  cv::Size2d plate_size_mm_;
  Clock clock_;
  std::vector<MarkerCornersMm> marker_corners_mm_;
  std::optional<MazeGrid> maze_;
  std::map<std::pair<int, int>, cv::Mat> static_masks_;  // by (width, height) of the rectified image
  cv::Mat previous_;                                      // empty: nothing to compare with
  std::optional<EditCheck> last_check_;
  int hand_checks_ = 0;
  int clear_checks_ = 0;
  int markers_missing_frames_ = 0;
  bool is_hand_ = false;
  bool is_occluded_ = true;  // until the markers are seen
  std::optional<double> still_since_s_;
  bool is_edit_pending_ = true;  // an edit has not been scanned yet (start-up counts as one)
};

}  // namespace ondos::vision
