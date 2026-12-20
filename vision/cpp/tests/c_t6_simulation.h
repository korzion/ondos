// The simulated game of C-T6 (#307): a ball rolling on the demo plate under a tilt that changes every few seconds,
// bouncing off the walls, and its synthetic camera clip, as vision/fixtures/C-T6/simulate_game.py makes them.
//
// ASSUMPTION (#58): no game has been recorded on the real plate yet. The ball rolls on the plate of the C-T6 maze
// (only outer walls) and every impact at least kLabelMinHitSpeedMmS fast counts as a hit, in place of the hits a
// person would label from the video. The tilts come from Python's random numbers (PythonRandom), so the game is the
// same as in Python: the same positions and the same hits.
//
// ASSUMPTION (#242): until a game is recorded with the camera, C-T6 also plays a synthetic clip through VisionNode:
// the simulated game drawn as camera frames (the plate of maze.json, its markers and the ball) with camera noise. The
// plate is still and level for still_s at the start, so that Vision can calibrate and read the maze, then the game
// starts. The frames go to a function (FrameSink); the C-T6 test hands them to the clip writer of #299.
#pragma once

#include <functional>
#include <opencv2/core.hpp>
#include <string>
#include <vector>

#include "camera_frames.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/board_calibrator.h"
#include "python_random.h"

namespace ondos::vision::tests {

// ASSUMPTION (#242): the impacts written as hits are those at least this fast. It is the starting value of
// wall_hit_min_speed_mm_s, written here so that the expected hits do not follow a change of Vision's default.
constexpr double kLabelMinHitSpeedMmS = 30.0;
constexpr double kCameraFpsHz = 30.0;

// A hit of the simulation: when (rounded to 1 ms, as Python writes it) and which wall side (IF-04: n, e, s, w).
struct GameHit {
  double t_s = 0.0;
  std::string wall_side;
};

// The ball at one camera frame, and the hits since the frame before.
struct GameFrame {
  double t_s = 0.0;
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
  std::vector<GameHit> hits;
};

// The game frame by frame. The ball starts at rest in the start cell at time 0; the first frame comes one frame
// period later. The random numbers are taken in the order of Python's _game_frames.
std::vector<GameFrame> game_frames(PythonRandom& random, const MazeGrid& maze, double min_hit_speed_mm_s,
                                   double duration_s);

// What the synthetic clip shows: its hits (t_s counted from the first frame) and the number of frames.
struct SyntheticGame {
  std::vector<GameHit> hits;
  int frame_count = 0;
};

// Gets each frame of the clip with its time from the first frame.
using GameFrameSink = std::function<void(const cv::Mat& frame, double t_s)>;

// The synthetic clip from the plate frame without the ball and the camera height that calibrate_camera measured on
// it. synthetic: game_s, still_s, seed, noise_sigma (the C-T6 params.json).
SyntheticGame synthetic_game_frames(const MazeGrid& maze, const Json& synthetic, const cv::Mat& plate,
                                    double camera_height_mm, const GameFrameSink& sink);

// write_synthetic_clip() of simulate_game.py: the clip of the game on the plate and camera of config (any type that
// camera_frame() and BoardCalibrator take, such as the VisionConfig of #300).
template <typename Config>
SyntheticGame synthetic_game_clip(const MazeGrid& maze, const Json& synthetic, const Config& config,
                                  const GameFrameSink& sink) {
  const cv::Mat plate = camera_frame(maze, config);  // the frame without the ball; the ball is drawn on a copy
  const double camera_height_mm = BoardCalibrator(config).calibrate(plate).camera_height_mm;
  return synthetic_game_frames(maze, synthetic, plate, camera_height_mm, sink);
}

}  // namespace ondos::vision::tests
