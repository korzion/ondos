// EventDetector (#304): the tests of vision/tests/test_event_detector.py, on the example maze (2 x 2 cells of 40 mm,
// 4 mm walls, 12 mm ball, exit marker r = 8 mm at 20, -20).
//
// Cell (0, 0) spans x -40..0 and y -40..0 and has walls on E, S and W; its E wall face is at x = -2.
// Cell (1, 0) spans y 0..40 and has walls on N and W; its N wall face is at y = 38.
// With wall_hit_margin_mm = 2 the ball (radius 6) is within reach of a face at 8 mm or less.
#include "ondos/vision/event_detector.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "maze_layouts.h"
#include "ondos/ball_filter.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/vision_variables.h"
#include "python_random.h"

namespace ondos::vision {
namespace {

constexpr double kExitXMm = 20.0;
constexpr double kExitYMm = -20.0;
constexpr double kExitRadiusMm = 8.0;
constexpr double kOutsideExitMm = 5.0;  // C-R4: false 5 mm outside the marker
constexpr double kJustInsideMm = 0.5;
constexpr double kMarginMm = 2.0;
constexpr double kMinSpeedMmS = 30.0;
constexpr double kFastMmS = 200.0;
constexpr double kSlowMmS = 20.0;
constexpr double kCell00CentreMm = -20.0;  // x and y of the centre of cell (0, 0)
constexpr double kEFaceXMm = -2.0;
constexpr double kOutOfReachMm = 12.0;  // distance from a wall face larger than radius + margin
constexpr double kInReachMm = 7.0;

MazeGrid example_maze() { return MazeGrid::load(ONDOS_EXAMPLE_MAZE_FILE); }

// The variables of the tests; they must outlive the detector, which reads them in every sample.
VisionVariables test_variables(double min_speed_mm_s = kMinSpeedMmS) {
  VisionVariables variables;
  variables.apply(Json{{"wall_hit_margin_mm", kMarginMm}, {"wall_hit_min_speed_mm_s", min_speed_mm_s}});
  return variables;
}

// A measured ball; meas_mm sets a measurement that differs from the filtered position.
BallState ball(double x_mm, double y_mm, double vx_mm_s = 0.0, double vy_mm_s = 0.0,
               std::optional<std::array<double, 2>> meas_mm = std::nullopt) {
  BallState state;
  state.x_mm = x_mm;
  state.y_mm = y_mm;
  state.vx_mm_s = vx_mm_s;
  state.vy_mm_s = vy_mm_s;
  state.is_visible = true;
  state.is_predicted = false;
  state.meas_x_mm = meas_mm ? (*meas_mm)[0] : x_mm;
  state.meas_y_mm = meas_mm ? (*meas_mm)[1] : y_mm;
  return state;
}

// All wall hits found in these samples, in order.
std::vector<msg::VisionEvent> run(EventDetector& detector, const std::vector<BallState>& samples) {
  const MazeGrid maze = example_maze();
  std::vector<msg::VisionEvent> hits;
  for (const BallState& sample : samples) {
    for (msg::VisionEvent& hit : detector.update(sample, maze).wall_hits) {
      hits.push_back(std::move(hit));
    }
  }
  return hits;
}

// Fast towards the E wall of cell (0, 0); the speed drops sharply once the ball reaches it.
std::vector<BallState> hit_on_e_wall() {
  return {
      ball(kEFaceXMm - 2 * kOutOfReachMm, kCell00CentreMm, kFastMmS),
      ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
      ball(kEFaceXMm - kInReachMm, kCell00CentreMm, kFastMmS),
      ball(kEFaceXMm - kInReachMm + 1.0, kCell00CentreMm, 0.3 * kFastMmS),
      ball(kEFaceXMm - kInReachMm, kCell00CentreMm, -0.5 * kFastMmS),
  };
}

std::vector<std::pair<msg::WallSide, Cell>> sides_and_cells(const std::vector<msg::VisionEvent>& hits) {
  std::vector<std::pair<msg::WallSide, Cell>> result;
  for (const msg::VisionEvent& hit : hits) {
    result.emplace_back(hit.wall_side.value(), hit.cell);
  }
  return result;
}

// ------------------------------------------------------------ is_on_exit (C-R4)

TEST(EventDetector, BallOnTheMarkerIsOnExit) {
  const VisionVariables variables = test_variables();
  for (const auto& [dx_mm, dy_mm] : std::vector<std::pair<double, double>>{
           {0.0, 0.0}, {kExitRadiusMm - kJustInsideMm, 0.0}, {0.0, -(kExitRadiusMm - kJustInsideMm)}}) {
    EventDetector detector(variables);
    EXPECT_TRUE(detector.update(ball(kExitXMm + dx_mm, kExitYMm + dy_mm), example_maze()).is_on_exit)
        << dx_mm << ", " << dy_mm;
  }
}

TEST(EventDetector, Ball5MmOutsideTheMarkerIsNotOnExit) {
  const VisionVariables variables = test_variables();
  const double distance_mm = kExitRadiusMm + kOutsideExitMm;
  for (const auto& [dx, dy] : std::vector<std::pair<int, int>>{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
    EventDetector detector(variables);
    const BallState sample = ball(kExitXMm + dx * distance_mm, kExitYMm + dy * distance_mm);
    EXPECT_FALSE(detector.update(sample, example_maze()).is_on_exit) << dx << ", " << dy;
  }
}

TEST(EventDetector, IsOnExitUsesTheMeasuredCentreNotTheFilteredOne) {
  const VisionVariables variables = test_variables();
  const std::array<double, 2> exit_mm{kExitXMm, kExitYMm};
  const std::array<double, 2> outside_mm{kExitXMm, kExitYMm + kExitRadiusMm + kOutsideExitMm};
  EventDetector first(variables);
  EXPECT_FALSE(first.update(ball(exit_mm[0], exit_mm[1], 0.0, 0.0, outside_mm), example_maze()).is_on_exit);
  EventDetector second(variables);
  EXPECT_TRUE(second.update(ball(outside_mm[0], outside_mm[1], 0.0, 0.0, exit_mm), example_maze()).is_on_exit);
}

TEST(EventDetector, ABallWithoutAMeasurementIsNotOnExitAndHasNoEvents) {
  const VisionVariables variables = test_variables();
  BallState predicted = ball(kExitXMm, kExitYMm);
  predicted.is_predicted = true;
  BallState lost = ball(kExitXMm, kExitYMm);
  lost.is_visible = false;
  BallState unmeasured = ball(kExitXMm, kExitYMm);
  unmeasured.meas_x_mm.reset();
  unmeasured.meas_y_mm.reset();
  for (const BallState& sample : {predicted, lost, unmeasured}) {
    EventDetector detector(variables);
    const EventDetection detection = detector.update(sample, example_maze());
    EXPECT_FALSE(detection.is_on_exit);
    EXPECT_TRUE(detection.wall_hits.empty());
  }
}

TEST(EventDetector, WithASelectedTargetTheExitIsTheCentreOfItsCell) {
  // C-R4: within exit_radius_mm of the centre of the target cell, false 5 mm outside; the marker does not count.
  const VisionVariables variables = test_variables();
  const Cell target{1, 1};  // x and y 0..40
  constexpr double kTargetCentreMm = 20.0;
  const auto is_on_exit = [&](double x_mm, double y_mm) {
    EventDetector detector(variables);
    return detector.update(ball(x_mm, y_mm), example_maze(), target).is_on_exit;
  };
  EXPECT_TRUE(is_on_exit(kTargetCentreMm, kTargetCentreMm));
  EXPECT_TRUE(is_on_exit(kTargetCentreMm + kExitRadiusMm - kJustInsideMm, kTargetCentreMm));
  EXPECT_FALSE(is_on_exit(kTargetCentreMm + kExitRadiusMm + kOutsideExitMm, kTargetCentreMm));
  EXPECT_FALSE(is_on_exit(kExitXMm, kExitYMm));
}

// ------------------------------------------------------------ wall hits (C-R6)

TEST(EventDetector, AFastBallStoppedByAWallIsOneHit) {
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<msg::VisionEvent> hits = run(detector, hit_on_e_wall());
  ASSERT_EQ(hits.size(), 1U);
  EXPECT_EQ(hits[0].kind, msg::EventKind::kWallHit);
  EXPECT_EQ(hits[0].cell, (Cell{0, 0}));
  EXPECT_EQ(hits[0].x_mm, kEFaceXMm - kInReachMm + 1.0);
  EXPECT_EQ(hits[0].y_mm, kCell00CentreMm);
  EXPECT_EQ(hits[0].wall_side, msg::WallSide::kE);
  EXPECT_EQ(hits[0].impact_speed_mm_s, kFastMmS);
}

TEST(EventDetector, ASecondContactAfterLeavingTheWallIsASecondHit) {
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  std::vector<BallState> samples = hit_on_e_wall();
  samples.push_back(ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, -kFastMmS));  // away
  for (const BallState& sample : hit_on_e_wall()) {
    samples.push_back(sample);
  }
  EXPECT_EQ(run(detector, samples).size(), 2U);
}

TEST(EventDetector, TheSpeedJustBeforeTheBallReachesTheWallCountsAsTheImpactSpeed) {
  // The filtered speed can already have dropped in the first frame within reach.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<msg::VisionEvent> hits =
      run(detector, {ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
                     ball(kEFaceXMm - kInReachMm, kCell00CentreMm, 0.4 * kFastMmS)});
  ASSERT_EQ(hits.size(), 1U);
  EXPECT_EQ(hits[0].impact_speed_mm_s, kFastMmS);
}

TEST(EventDetector, ABallRollingAlongAWallIsNoHit) {
  // Within reach of the S wall of cell (0, 0) the whole time, but moving along it.
  constexpr double kSFaceYMm = -38.0;
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  std::vector<BallState> samples;
  for (const double x_mm : {-30.0, -25.0, -20.0, -15.0}) {
    samples.push_back(ball(x_mm, kSFaceYMm + kInReachMm, kFastMmS));
  }
  samples.push_back(ball(-12.0, kSFaceYMm + kInReachMm));
  EXPECT_TRUE(run(detector, samples).empty());
}

TEST(EventDetector, ASlowBallStoppingAtAWallIsNoHit) {
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  EXPECT_TRUE(run(detector, {ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kSlowMmS),
                             ball(kEFaceXMm - kInReachMm, kCell00CentreMm, kSlowMmS),
                             ball(kEFaceXMm - kInReachMm + 1.0, kCell00CentreMm)})
                  .empty());
}

TEST(EventDetector, TheMinimumSpeedIsReadOnEveryUpdate) {
  // wall_hit_min_speed_mm_s is a live variable (C.7): a change after the detector was made is used at once.
  VisionVariables variables = test_variables();
  EventDetector detector(variables);
  variables.apply(Json{{"wall_hit_min_speed_mm_s", 2 * kFastMmS}});
  EXPECT_TRUE(run(detector, hit_on_e_wall()).empty());
}

TEST(EventDetector, TheMarginIsReadOnEveryUpdate) {
  // wall_hit_margin_mm is live too: with no margin the ball 7 mm from the face (radius 6) is out of reach.
  VisionVariables variables = test_variables();
  EventDetector detector(variables);
  variables.apply(Json{{"wall_hit_margin_mm", 0.0}});
  EXPECT_TRUE(run(detector, {ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
                             ball(kEFaceXMm - kInReachMm, kCell00CentreMm, 0.3 * kFastMmS)})
                  .empty());
}

TEST(EventDetector, NoHitWhereTheCellHasNoWall) {
  // Cell (0, 0) is open to the north: a ball stopping near that border hits nothing.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  EXPECT_TRUE(run(detector, {ball(kCell00CentreMm, -14.0, 0.0, kFastMmS), ball(kCell00CentreMm, -7.0, 0.0, kFastMmS),
                             ball(kCell00CentreMm, -6.0)})
                  .empty());
}

TEST(EventDetector, AHitNamesTheSideOfTheWall) {
  // From the cell centre the wall face is 18 mm away: the ball reaches it in the third sample.
  struct Case {
    msg::WallSide side;
    Cell cell;
    std::array<double, 2> start_mm;
    std::array<int, 2> direction;
  };
  const std::vector<Case> cases = {
      {msg::WallSide::kN, {1, 0}, {-20.0, 20.0}, {0, 1}},
      {msg::WallSide::kE, {0, 0}, {kCell00CentreMm, kCell00CentreMm}, {1, 0}},
      {msg::WallSide::kS, {0, 0}, {kCell00CentreMm, kCell00CentreMm}, {0, -1}},
      {msg::WallSide::kW, {0, 0}, {kCell00CentreMm, kCell00CentreMm}, {-1, 0}},
  };
  const std::array<double, 4> steps_mm = {0.0, 6.0, 11.0, 12.0};
  const std::array<double, 4> speeds_mm_s = {kFastMmS, kFastMmS, kFastMmS, 0.0};
  const VisionVariables variables = test_variables();
  for (const Case& c : cases) {
    EventDetector detector(variables);
    std::vector<BallState> samples;
    for (std::size_t i = 0; i < steps_mm.size(); ++i) {
      samples.push_back(ball(c.start_mm[0] + c.direction[0] * steps_mm[i], c.start_mm[1] + c.direction[1] * steps_mm[i],
                             c.direction[0] * speeds_mm_s[i], c.direction[1] * speeds_mm_s[i]));
    }
    const std::vector<std::pair<msg::WallSide, Cell>> expected = {{c.side, c.cell}};
    EXPECT_EQ(sides_and_cells(run(detector, samples)), expected) << to_string(c.side);
  }
}

TEST(EventDetector, AContactGoesOnIntoTheNextCellAlongTheSameWall) {
  // Cells (1, 0) and (1, 1) both have their N wall: a fast ball crossing between them still hits it once.
  constexpr double kNFaceYMm = 38.0;
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<msg::VisionEvent> hits =
      run(detector, {ball(-19.0, kNFaceYMm - kOutOfReachMm - 7.0, kFastMmS, kFastMmS),
                     ball(-12.0, kNFaceYMm - kOutOfReachMm, kFastMmS, kFastMmS),
                     ball(-5.0, kNFaceYMm - kInReachMm, kFastMmS, kFastMmS),
                     ball(2.0, kNFaceYMm - kInReachMm, kFastMmS, 0.3 * kFastMmS)});
  const std::vector<std::pair<msg::WallSide, Cell>> expected = {{msg::WallSide::kN, {1, 1}}};
  EXPECT_EQ(sides_and_cells(hits), expected);
}

TEST(EventDetector, ADropAfterTheBallLeftTheReachStillCountsWhileItMovesTowardsTheWall) {
  // The filtered speed lags: it can drop only when the ball is back out of reach after the bounce.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<msg::VisionEvent> hits =
      run(detector, {ball(kEFaceXMm - kOutOfReachMm - 5.0, kCell00CentreMm, kFastMmS),
                     ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
                     ball(kEFaceXMm - kInReachMm, kCell00CentreMm, kFastMmS),
                     ball(kEFaceXMm - kInReachMm - 2.0, kCell00CentreMm, 0.75 * kFastMmS),
                     ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, 0.2 * kFastMmS)});
  ASSERT_EQ(hits.size(), 1U);
  EXPECT_EQ(hits[0].wall_side, msg::WallSide::kE);
  EXPECT_EQ(hits[0].x_mm, kEFaceXMm - kOutOfReachMm);
}

TEST(EventDetector, AContactEndsAfterTooManyFramesOutOfReach) {
  // kMaxFramesOutOfReach frames out of reach still belong to the contact and a drop then is a hit; one frame more
  // ends the contact, so the same drop is no hit.
  const VisionVariables variables = test_variables();
  for (const int frames_out_of_reach : {kMaxFramesOutOfReach, kMaxFramesOutOfReach + 1}) {
    EventDetector detector(variables);
    std::vector<BallState> samples = {ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
                                      ball(kEFaceXMm - kInReachMm, kCell00CentreMm, kFastMmS)};
    for (int frame = 0; frame < frames_out_of_reach; ++frame) {
      samples.push_back(ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS));
    }
    samples.push_back(ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, 0.1 * kFastMmS));
    const std::size_t expected_hits = frames_out_of_reach <= kMaxFramesOutOfReach ? 1U : 0U;
    EXPECT_EQ(run(detector, samples).size(), expected_hits) << frames_out_of_reach << " frames out of reach";
  }
}

TEST(EventDetector, ABounceBetweenTwoFramesCountsWhenTheLastStepWouldHaveReachedTheWall) {
  // No frame within reach: 12 mm, then 12 mm again after bouncing back, at a step of 9 mm per frame.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<msg::VisionEvent> hits = run(detector, {ball(kEFaceXMm - 30.0, kCell00CentreMm, kFastMmS),
                                                            ball(kEFaceXMm - 21.0, kCell00CentreMm, kFastMmS),
                                                            ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm, kFastMmS),
                                                            ball(kEFaceXMm - kOutOfReachMm, kCell00CentreMm,
                                                                 0.4 * kFastMmS)});
  const std::vector<std::pair<msg::WallSide, Cell>> expected = {{msg::WallSide::kE, {0, 0}}};
  EXPECT_EQ(sides_and_cells(hits), expected);
}

TEST(EventDetector, ANewMazeStartsWithoutContacts) {
  // A drop right after the maze changed is no hit of a wall of the old maze.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const MazeGrid maze = example_maze();
  const std::vector<BallState> samples = hit_on_e_wall();
  for (std::size_t i = 0; i < 3; ++i) {
    detector.update(samples[i], maze);
  }
  Json fields = maze.to_json();
  fields["maze_id"] = "other";
  EXPECT_TRUE(detector.update(samples[3], MazeGrid::from_json(fields)).wall_hits.empty());
}

TEST(EventDetector, AMazeWithTheSameContentsIsTheSameMaze) {
  // ASSUMPTION of event_detector.h: a copy of the maze (a C++ caller's maze in another place) keeps the contacts.
  const VisionVariables variables = test_variables();
  EventDetector detector(variables);
  const std::vector<BallState> samples = hit_on_e_wall();
  for (std::size_t i = 0; i < 3; ++i) {
    detector.update(samples[i], example_maze());
  }
  EXPECT_EQ(detector.update(samples[3], example_maze()).wall_hits.size(), 1U);
}

// ------------------------------------------------------------ wall hits through the real BallFilter (#181)

// The open demo plate: 8 x 8 cells of 25 mm, outer walls only, written like the team mazes in maze_layouts.
constexpr char kOpenRoom[] = R"(
#################
#x..............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#...............#
#######E#########
)";
constexpr double kRoomFaceMm = 99.0;  // its E wall face is at x = 99, its S wall face at y = -99
constexpr double kHalf = 0.5;         // a ball radius is half its diameter
constexpr double kCameraFpsHz = 30.0;
constexpr double kMeasNoiseMm = 0.5;
constexpr std::uint32_t kRuns = 20;
constexpr double kStartXMm = -90.0;
constexpr double kRunAfterS = 1.0;  // time the ball is followed after it reached the wall
constexpr std::array<double, 6> kRowCentresYMm = {-62.5, -37.5, -12.5, 12.5, 37.5, 62.5};
constexpr double kTwoPi = 6.283185307179586;  // Python's random.TWOPI

MazeGrid open_room() { return tests::maze_from_text("open-room", kOpenRoom); }

// Python's random.gauss(mu, sigma), with its cached second value, on PythonRandom.
class PythonGauss {
 public:
  explicit PythonGauss(tests::PythonRandom& random) : random_(random) {}

  double gauss(double mu, double sigma) {
    double z = 0.0;
    if (next_) {
      z = *next_;
      next_.reset();
    } else {
      const double x2pi = random_.random() * kTwoPi;
      const double g2rad = std::sqrt(-2.0 * std::log(1.0 - random_.random()));
      z = std::cos(x2pi) * g2rad;
      next_ = std::sin(x2pi) * g2rad;
    }
    return mu + z * sigma;
  }

 private:
  tests::PythonRandom& random_;
  std::optional<double> next_;
};

using PositionAt = std::function<std::array<double, 2>(double t_s)>;

// Number of wall hits when a ball at position_at(t) is measured at 30 fps with camera noise and filtered by the
// BallFilter of BallTracker, as VisionNode does it. The noise is Python's for the same seed, as in the Python test.
std::size_t filtered_run(const MazeGrid& maze, const PositionAt& position_at, std::uint32_t seed, double duration_s) {
  tests::PythonRandom random(seed);
  PythonGauss noise(random);
  const VisionVariables variables;
  BallFilter ball_filter(variables.get("filter_noise").get<double>(), variables.get("lost_timeout_ms").get<double>());
  EventDetector detector(variables);
  const double phase_s = random.random() / kCameraFpsHz;  // where the bounce falls between two frames
  std::size_t hits = 0;
  const auto frames = static_cast<int>(std::lround(duration_s * kCameraFpsHz));
  for (int frame = 0; frame < frames; ++frame) {
    const double t_s = phase_s + frame / kCameraFpsHz;
    const std::array<double, 2> position_mm = position_at(t_s);
    const double meas_x_mm = position_mm[0] + noise.gauss(0.0, kMeasNoiseMm);
    const double meas_y_mm = position_mm[1] + noise.gauss(0.0, kMeasNoiseMm);
    const BallEstimate estimate = ball_filter.update(BoardPoint{meas_x_mm, meas_y_mm}, t_s);
    const BallState state{estimate.x_mm,       estimate.y_mm,         estimate.vx_mm_s, estimate.vy_mm_s,
                          estimate.is_visible, estimate.is_predicted, meas_x_mm,        meas_y_mm};
    hits += detector.update(state, maze).wall_hits.size();
  }
  return hits;
}

TEST(EventDetector, ABallRollingIntoAWallThroughTheBallFilterIsOneHit) {
  // It stops at the E wall or bounces back with this share of its speed; every run gives exactly one hit.
  const MazeGrid maze = open_room();
  const double contact_x_mm = kRoomFaceMm - kHalf * maze.ball_diameter_mm();
  for (const double speed_mm_s : {100.0, 200.0, 300.0, 400.0, 500.0}) {
    for (const double speed_kept : {0.0, 0.3, 0.6}) {
      const double contact_s = (contact_x_mm - kStartXMm) / speed_mm_s;
      for (std::uint32_t seed = 0; seed < kRuns; ++seed) {
        const double y_mm = kRowCentresYMm[seed % kRowCentresYMm.size()];
        const PositionAt position_at = [&](double t_s) -> std::array<double, 2> {
          if (t_s < contact_s) {
            return {kStartXMm + speed_mm_s * t_s, y_mm};
          }
          return {contact_x_mm - speed_kept * speed_mm_s * (t_s - contact_s), y_mm};
        };
        EXPECT_EQ(filtered_run(maze, position_at, seed, contact_s + kRunAfterS), 1U)
            << "speed " << speed_mm_s << ", kept " << speed_kept << ", seed " << seed;
      }
    }
  }
}

TEST(EventDetector, ABallRollingAlongAWallThroughTheBallFilterIsNoHit) {
  // Along the S wall, 1 mm from touching it, from the W side of the plate to the middle.
  const MazeGrid maze = open_room();
  const double y_mm = -kRoomFaceMm + kHalf * maze.ball_diameter_mm() + 1.0;
  for (const double speed_mm_s : {100.0, 300.0, 500.0}) {
    for (std::uint32_t seed = 0; seed < kRuns; ++seed) {
      const PositionAt position_at = [&](double t_s) -> std::array<double, 2> {
        return {kStartXMm + speed_mm_s * t_s, y_mm};
      };
      EXPECT_EQ(filtered_run(maze, position_at, seed, -kStartXMm / speed_mm_s), 0U)
          << "speed " << speed_mm_s << ", seed " << seed;
    }
  }
}

TEST(EventDetector, ABallLeavingAWallEndAndBrakingInAnOpenCellIsNoHit) {
  // North along the E wall of (0, 0); where it ends, straight east into (1, 1), braking to a stop at its centre, far
  // from any wall (#181 review). The contact with the E wall must not last until the braking.
  constexpr double kBallRadiusMm = 6.0;
  constexpr double kPressedGapMm = 0.5;
  constexpr double kStartXMmAtWallEnd = kEFaceXMm - kBallRadiusMm - kPressedGapMm;  // against the E wall of (0, 0)
  constexpr double kStartYMmAtWallEnd = 0.0;                                          // at its end
  constexpr double kOpenCellCentreMm = 20.0;  // x and y of the centre of (1, 1)
  constexpr double kAlongWallMm = 30.0;
  constexpr double kBrakeMm = 10.0;
  const double to_x_mm = kOpenCellCentreMm - kStartXMmAtWallEnd;
  const double to_y_mm = kOpenCellCentreMm - kStartYMmAtWallEnd;
  const double leg_mm = std::hypot(to_x_mm, to_y_mm);
  for (const double speed_mm_s : {60.0, 100.0, 150.0}) {
    const double along_s = kAlongWallMm / speed_mm_s;
    const double cruise_s = (leg_mm - kBrakeMm) / speed_mm_s;
    const double brake_s = 2 * kBrakeMm / speed_mm_s;  // uniform braking from speed_mm_s to 0 over kBrakeMm
    const auto distance_on_leg_mm = [&](double t_s) {
      if (t_s < cruise_s) {
        return speed_mm_s * t_s;
      }
      const double braking_s = std::min(t_s - cruise_s, brake_s);
      return leg_mm - kBrakeMm + speed_mm_s * braking_s - speed_mm_s * braking_s * braking_s / (2 * brake_s);
    };
    const PositionAt position_at = [&](double t_s) -> std::array<double, 2> {
      if (t_s < along_s) {
        return {kStartXMmAtWallEnd, kStartYMmAtWallEnd - kAlongWallMm + speed_mm_s * t_s};
      }
      const double share = distance_on_leg_mm(t_s - along_s) / leg_mm;
      return {kStartXMmAtWallEnd + share * to_x_mm, kStartYMmAtWallEnd + share * to_y_mm};
    };
    for (std::uint32_t seed = 0; seed < kRuns; ++seed) {
      EXPECT_EQ(filtered_run(example_maze(), position_at, seed, along_s + cruise_s + brake_s + kRunAfterS), 0U)
          << "speed " << speed_mm_s << ", seed " << seed;
    }
  }
}

}  // namespace
}  // namespace ondos::vision
