// Fixed limits GameManager uses, with the place in the design document each one comes from.
// They are not in shared/interfaces/constants.json yet, so they are named here (as in game_limits.ts).
#pragma once

#include <chrono>

namespace ondos::control_station {

// IF-05: game/state is published at 10 Hz (E-R9).
inline constexpr std::chrono::milliseconds kHeartbeatPeriod{100};

// IF-02 platform/state, reader "Control Station game management": 200 ms (sections 5.3, 5.4).
inline constexpr double kPlatformStateMaxAgeMs = 200.0;

// IF-04 vision/ball, reader "Control Station game management": 200 ms (section 5.3 resume rule).
inline constexpr double kBallMaxAgeMs = 200.0;

// IF-04 plan/route, reader "E GameManager": 300 ms (section 5.3 resume rule).
inline constexpr double kRouteMaxAgeMs = 300.0;

// IF-04 vision/edit_state, reader "E GameManager": 2 s (section 5.3 resume rule).
inline constexpr double kEditStateMaxAgeMs = 2000.0;

// IF-02 glove/state gives 200 ms only for the Control Station reader; GameManager uses the same limit to decide
// whether the glove is connected.
inline constexpr double kGloveStateMaxAgeMs = 200.0;

// How long main.cpp waits for the retained game/state of a previous run once connected (section 5.4).
inline constexpr std::chrono::milliseconds kRetainedStateWait{500};

}  // namespace ondos::control_station
