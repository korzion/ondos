// StuckBallRescue: shakes the plate when the ball is stuck, e.g. in a dent of the plate.
//
// ASSUMPTION: not in D.5. The AI Controller sees one ball sample at a time, so it cannot know that the ball has not
// moved for seconds. This class watches the samples. It works the same for the AI and the PID Controller and is off
// unless AutoControllerApp gets rescue_stuck_ball.
//
// Stuck: the measured ball stays within a few mm for 2 s and is not at its target. Then the plate tilts from corner to
// corner, because both axes together tilt it further than one, until the ball has moved or the shake is over. A shake
// that follows one without success has another frequency and the other diagonal.
#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <vector>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {

class StuckBallRescue {
 public:
  // The tilt to send instead of the controller's command; empty when the controller goes on. Call it for every answered
  // ball sample. targets are the points of its route, at least one; the tilt is never above max_tilt_deg.
  std::optional<TargetTiltDeg> command(const msg::VisionBall& ball, const std::vector<BoardPoint>& targets,
                                       double timestamp_s, double max_tilt_deg);

  // Forgets the samples and stops a shake.
  void reset();

  [[nodiscard]] bool is_shaking() const { return shake_.has_value(); }

 private:
  struct Sample {
    double timestamp_s = 0.0;
    BoardPoint ball_mm;
  };
  struct Shake {
    Sample start;
    TargetTiltDeg corner;  // -1 or 1 on each axis: the corner of the plate nearest to the route, or the one beside it
    double frequency_hz = 0.0;
  };

  void add_sample(const Sample& sample);
  [[nodiscard]] bool has_stayed() const;
  [[nodiscard]] Shake next_shake(const Sample& start, const std::vector<BoardPoint>& targets);

  std::deque<Sample> samples_;  // the last 2 s
  std::optional<Shake> shake_;
  std::size_t shake_count_ = 0;  // at this place, since the ball last moved
  BoardPoint last_shake_mm_;  // where the ball was stuck at the last shake
};

}  // namespace ondos::auto_controller
