// RestingBallPush: tilts the plate further while the ball rests, until it rolls.
//
// ASSUMPTION: not in D.5. On the real plate a resting ball needs 2 to 3 deg before it rolls, at some places 4 deg, and
// up to 2 deg of a command is lost in the play of the plate (recordings of 25 and 27 December). The model sees one ball
// sample at a time, so it cannot know how long the ball has rested, and it repeats a command that is too small.
//
// The direction stays the one of the command. The first sample of a rolling ball gets the command unchanged.
// StuckBallRescue is for a ball that does not roll at the limit either.
#pragma once

#include <optional>
#include <vector>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {

class RestingBallPush {
 public:
  // The tilt to send for this command. Call it for every answered ball sample. targets are the points of its route, at
  // least one. A command is made larger up to limit_deg on its larger axis, never smaller.
  TargetTiltDeg apply(const TargetTiltDeg& command, const msg::VisionBall& ball, const std::vector<BoardPoint>& targets,
                      double timestamp_s, double limit_deg);

  // Forgets how long the ball has rested.
  void reset();

 private:
  std::optional<double> resting_since_s_;  // timestamp of the first sample at rest
};

}  // namespace ondos::auto_controller
