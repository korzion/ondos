// BallTracker (C.5): finds the ball by colour, corrects the parallax and filters position and speed.
#pragma once

#include <opencv2/core.hpp>
#include <optional>
#include <vector>

#include "ondos/ball_filter.h"
#include "ondos/board_point.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// ASSUMPTION (#47): the ball is found by colour and size (C.5, C.8), but no size limit is given. A blob is the ball
// when its diameter differs from ball_diameter_mm by at most this part of it; of several such blobs the one nearest
// to the ball size is taken. STARTING VALUE, to be tuned in tests.
constexpr double kBallSizeTolerance = 0.5;

// Finds the ball in each frame and gives its state in the board frame.
class BallTracker {
 public:
  // Reads the variables and the calibrator at every update(); both must outlive the tracker.
  BallTracker(const VisionVariables& variables, const BoardCalibrator& calibrator);

  // The ball size of the last valid maze (C.7: ball_diameter_mm applies from the next read_maze).
  // ASSUMPTION (#48): an addition to C.5, so that the size reaches BallTracker without a restart.
  void set_ball_diameter_mm(double diameter_mm);

  // Ball state for the frame (BGR) taken at t_s. The calibrator must have seen this frame before.
  BallState update(const cv::Mat& frame, double t_s);

 private:
  // filter_noise and lost_timeout_ms are live (C.7): the filter gets the values in use before every frame.
  void use_live_filter_settings();
  // Board position of the ball in this frame; empty when no blob has the ball colour and size (C.8).
  [[nodiscard]] std::optional<BoardPoint> measure(const cv::Mat& frame) const;
  // Board position under the ball centre, from the plate position where the camera sees that centre.
  [[nodiscard]] BoardPoint correct_parallax(BoardPoint seen_mm) const;
  // Image centre of the ball-coloured blob nearest to the ball size; empty when no blob is near enough.
  [[nodiscard]] std::optional<cv::Point2d> find_ball_px(const cv::Mat& frame) const;
  // True when the image point lies on the plate (BoardCalibrator::plate_size_mm, centred on the board origin).
  // ASSUMPTION: not in C.5. The camera also sees what is next to the plate; on the real plate red cables and the red
  // e-stop button were taken for the ball whenever they fitted the ball size better than the ball itself. The ball
  // cannot leave the plate, so a blob outside it is never the ball.
  [[nodiscard]] bool is_on_the_plate(cv::Point2d centre_px) const;
  // Diameter on the board of a round blob with this image centre and area.
  [[nodiscard]] double diameter_mm(cv::Point2d centre_px, double area_px2) const;
  // Outlines of the image regions whose colour is inside the ball colour thresholds (C.7).
  [[nodiscard]] std::vector<std::vector<cv::Point>> ball_coloured_contours(const cv::Mat& frame) const;

  const VisionVariables& variables_;
  const BoardCalibrator& calibrator_;
  double ball_diameter_mm_;
  BallFilter filter_;
};

}  // namespace ondos::vision
