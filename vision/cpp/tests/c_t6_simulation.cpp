#include "c_t6_simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "maze_layouts.h"

namespace ondos::vision::tests {
namespace {

constexpr int kPhysicsStepsPerFrame = 10;
constexpr double kGravityMmS2 = 9810.0;
constexpr double kRollingFactor = 5.0 / 7.0;  // a solid ball rolling down a slope accelerates with 5/7 of g sin(tilt)
constexpr double kRollingDragPerS = 0.4;      // share of the speed lost per second while rolling
constexpr double kMaxTiltDeg = 3.0;
constexpr double kTiltHoldMinS = 1.5;  // the tilt changes after a random time in this range
constexpr double kTiltHoldMaxS = 4.0;
constexpr double kRestitution = 0.5;      // share of the speed towards a wall that the ball keeps after a bounce
constexpr double kRestSpeedMmS = 10.0;    // slower than this towards a wall, the ball stays at the wall
constexpr double kHalf = 0.5;  // a radius is half a diameter; a wall face is half the wall thickness inside the border
constexpr double kPi = 3.14159265358979323846;
constexpr int kTimeDecimals = 3;

struct Ball {
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
};

struct Bounce {
  const char* wall_side;
  double speed_mm_s;
};

double radians(double degrees) { return degrees * (kPi / 180.0); }  // as Python's math.radians

// Python's round(value, 3): the correctly rounded decimal, read back.
double round_ms(double value) {
  char text[64];
  std::snprintf(text, sizeof(text), "%.*f", kTimeDecimals, value);
  return std::strtod(text, nullptr);
}

double speed_after_bounce(double speed_mm_s) {
  return std::abs(speed_mm_s) < kRestSpeedMmS ? 0.0 : -kRestitution * speed_mm_s;
}

// Keeps the ball inside the outer walls (the only walls of the simulated plate).
std::vector<Bounce> bounce(Ball& ball, const MazeGrid& maze) {
  const double radius_mm = kHalf * maze.ball_diameter_mm();
  const BoardPoint origin = maze.origin_mm();
  const double low_x = origin.x_mm + kHalf * maze.wall_thickness_mm() + radius_mm;
  const double low_y = origin.y_mm + kHalf * maze.wall_thickness_mm() + radius_mm;
  const double high_x =
      origin.x_mm + maze.cols() * maze.cell_size_mm() - kHalf * maze.wall_thickness_mm() - radius_mm;
  const double high_y =
      origin.y_mm + maze.rows() * maze.cell_size_mm() - kHalf * maze.wall_thickness_mm() - radius_mm;
  struct Axis {
    double* position;
    double* speed;
    double low;
    double high;
    const char* low_side;
    const char* high_side;
  };
  const std::array<Axis, 2> axes{{{&ball.x_mm, &ball.vx_mm_s, low_x, high_x, "w", "e"},
                                  {&ball.y_mm, &ball.vy_mm_s, low_y, high_y, "s", "n"}}};
  std::vector<Bounce> bounces;
  for (const Axis& axis : axes) {
    double position = *axis.position;
    double speed = *axis.speed;
    if (position > axis.high && speed > 0) {
      bounces.push_back({axis.high_side, speed});
      position = axis.high;
      speed = speed_after_bounce(speed);
    } else if (position < axis.low && speed < 0) {
      bounces.push_back({axis.low_side, -speed});
      position = axis.low;
      speed = speed_after_bounce(speed);
    }
    *axis.position = std::min(std::max(position, axis.low), axis.high);
    *axis.speed = speed;
  }
  return bounces;
}

// One physics step; returns every bounce in it.
std::vector<Bounce> roll(Ball& ball, double tilt_x_deg, double tilt_y_deg, double dt_s, const MazeGrid& maze) {
  for (const auto& [speed, tilt_deg] : {std::pair<double*, double>{&ball.vx_mm_s, tilt_x_deg},
                                        std::pair<double*, double>{&ball.vy_mm_s, tilt_y_deg}}) {
    *speed += kRollingFactor * kGravityMmS2 * std::sin(radians(tilt_deg)) * dt_s;
    *speed *= 1.0 - kRollingDragPerS * dt_s;
  }
  ball.x_mm += ball.vx_mm_s * dt_s;
  ball.y_mm += ball.vy_mm_s * dt_s;
  return bounce(ball, maze);
}

}  // namespace

std::vector<GameFrame> game_frames(PythonRandom& random, const MazeGrid& maze, double min_hit_speed_mm_s,
                                   double duration_s) {
  const BoardPoint start = maze.cell_centre_mm(maze.start_cell().value());
  Ball ball{start.x_mm, start.y_mm};
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  double next_tilt_change_s = 0.0;
  const double frame_dt_s = 1.0 / kCameraFpsHz;
  const auto frame_count = static_cast<int>(std::nearbyint(duration_s * kCameraFpsHz));  // Python's round()
  std::vector<GameFrame> frames;
  for (int frame = 1; frame <= frame_count; ++frame) {
    const double t_s = frame * frame_dt_s;
    if (t_s >= next_tilt_change_s) {
      tilt_x_deg = random.uniform(-kMaxTiltDeg, kMaxTiltDeg);
      tilt_y_deg = random.uniform(-kMaxTiltDeg, kMaxTiltDeg);
      next_tilt_change_s = t_s + random.uniform(kTiltHoldMinS, kTiltHoldMaxS);
    }
    GameFrame result;
    for (int step = 0; step < kPhysicsStepsPerFrame; ++step) {
      const double step_t_s = t_s - frame_dt_s + (step + 1) * frame_dt_s / kPhysicsStepsPerFrame;
      for (const Bounce& hit : roll(ball, tilt_x_deg, tilt_y_deg, frame_dt_s / kPhysicsStepsPerFrame, maze)) {
        if (hit.speed_mm_s >= min_hit_speed_mm_s) {
          result.hits.push_back({round_ms(step_t_s), hit.wall_side});
        }
      }
    }
    result.t_s = t_s;
    result.x_mm = ball.x_mm;
    result.y_mm = ball.y_mm;
    result.vx_mm_s = ball.vx_mm_s;
    result.vy_mm_s = ball.vy_mm_s;
    frames.push_back(std::move(result));
  }
  return frames;
}

SyntheticGame synthetic_game_frames(const MazeGrid& maze, const Json& synthetic, const cv::Mat& plate,
                                    double camera_height_mm, const GameFrameSink& sink) {
  const auto seed = synthetic.at("seed").get<std::uint32_t>();
  const double noise_sigma = synthetic.at("noise_sigma");
  PythonRandom random(seed);
  // The ball centre is half a diameter above the plate, so a camera above the board centre sees it further out
  // (BallTracker corrects this); the frames draw it where the camera sees it.
  const double seen_further_out = camera_height_mm / (camera_height_mm - kHalf * maze.ball_diameter_mm());
  const cv::Scalar ball_bgr = bgr_of(kBallHsv);
  const double ball_radius_mm = kHalf * maze.ball_diameter_mm();  // the size Vision expects (maze.json)
  const auto still_frames = static_cast<int>(std::nearbyint(synthetic.at("still_s").get<double>() * kCameraFpsHz));
  const BoardPoint start = maze.cell_centre_mm(maze.start_cell().value());
  std::vector<BoardPoint> positions_mm(static_cast<std::size_t>(still_frames), start);
  SyntheticGame game;
  const double start_of_game_s = (still_frames - 1) / kCameraFpsHz;  // the game's time 0 is the last still frame
  for (const GameFrame& frame : game_frames(random, maze, kLabelMinHitSpeedMmS, synthetic.at("game_s"))) {
    positions_mm.push_back({frame.x_mm, frame.y_mm});
    for (const GameHit& hit : frame.hits) {
      game.hits.push_back({round_ms(start_of_game_s + hit.t_s), hit.wall_side});
    }
  }
  for (std::size_t index = 0; index < positions_mm.size(); ++index) {
    cv::Mat frame = plate.clone();
    const BoardPoint seen_mm{positions_mm[index].x_mm * seen_further_out, positions_mm[index].y_mm * seen_further_out};
    const cv::Mat ball = polygon_mask({outline_mm(seen_mm, ball_radius_mm, ball_radius_mm)}, frame.size());
    frame.setTo(ball_bgr, ball);
    Lighting lighting;
    lighting.noise_sigma = noise_sigma;
    lighting.seed = seed + static_cast<unsigned int>(index);
    sink(apply_lighting(frame, lighting), static_cast<double>(index) / kCameraFpsHz);
  }
  game.frame_count = static_cast<int>(positions_mm.size());
  return game;
}

}  // namespace ondos::vision::tests
