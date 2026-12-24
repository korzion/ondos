// PID inputs read from test JSON (fixtures and golden data), shared by run_test and the comparison tests.
// The ball fields are only those the PID uses, so the full vision/ball parser does not fit here.
#pragma once

#include <vector>

#include "ondos/auto_controller/pid_controller.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

inline PidGains gains_from(const Json& settings) {
  PidGains gains;
  gains.pid_kp_deg_per_mm = settings.at("pid_kp_deg_per_mm").get<double>();
  gains.pid_ki_deg_per_mm_per_s = settings.at("pid_ki_deg_per_mm_per_s").get<double>();
  gains.pid_kd_deg_per_mm_s = settings.at("pid_kd_deg_per_mm_s").get<double>();
  gains.pid_integral_limit_deg = settings.at("pid_integral_limit_deg").get<double>();
  return gains;
}

inline msg::VisionBall ball_from(const Json& ball_json) {
  msg::VisionBall ball;
  ball.x_mm = ball_json.at("x_mm").get<double>();
  ball.y_mm = ball_json.at("y_mm").get<double>();
  ball.vx_mm_s = ball_json.at("vx_mm_s").get<double>();
  ball.vy_mm_s = ball_json.at("vy_mm_s").get<double>();
  return ball;
}

inline BoardPoint point_from(const Json& pair) {
  return BoardPoint{pair.at(0).get<double>(), pair.at(1).get<double>()};
}

inline std::vector<BoardPoint> points_from(const Json& pairs) {
  std::vector<BoardPoint> points;
  for (const Json& pair : pairs) {
    points.push_back(point_from(pair));
  }
  return points;
}

}  // namespace ondos::auto_controller
