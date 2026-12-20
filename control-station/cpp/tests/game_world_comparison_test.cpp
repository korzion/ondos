// Comparison test of GameWorld: the C++ class gets the inputs of the real Python class and has to publish the same
// messages (CONTRIBUTING, "Comparison test"). The Python output is in golden/game_world.
#include "fixtures/game_world.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/json.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using test_support::run_for;

constexpr double kMsPerSecond = 1000.0;

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/game_world/python_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// The golden frame as publish_ball_frame's arguments (keyword arguments in Python).
BallFrame read_frame(const Json& frame) {
  BallFrame ball_frame;
  ball_frame.is_on_exit = frame.value("is_on_exit", false);
  if (frame.contains("position_mm")) {
    const Json& position = frame.at("position_mm");
    ball_frame.position_mm = BallFrame::PositionMm{position.at(0).get<double>(), position.at(1).get<double>()};
  }
  if (frame.contains("distance_to_exit_cells")) {
    ball_frame.is_distance_given = true;
    const Json& distance = frame.at("distance_to_exit_cells");
    if (!distance.is_null()) {
      ball_frame.distance_to_exit_cells = distance.get<int>();
    }
  }
  if (frame.contains("is_visible")) {
    ball_frame.is_visible = frame.at("is_visible").get<bool>();
  }
  return ball_frame;
}

// Does what the step says, half a period before a tick, then lets its ticks pass.
void run_step(EventLoop& loop, GameWorld& world, const Json& step, milliseconds period) {
  const std::string action = step.at("action");
  if (action == "change") {
    world.change(step.at("changes"));
  } else if (action == "reset") {
    world.reset();
  } else if (action == "scan") {
    world.publish_scan();
  } else if (action == "ball_frame") {
    world.publish_ball_frame(read_frame(step.at("frame")));
  } else if (action != "none") {
    throw std::runtime_error("unknown action in the golden steps: " + action);
  }
  run_for(loop, step.at("ticks").get<int>() * period);
}

// What the broker got on the world topics, as the golden holds it; sys/online is left out (Python's recorder did
// not see it).
std::vector<Json> world_messages() {
  std::vector<Json> messages;
  for (const auto& published : fakes::published()) {
    if (published.topic.rfind("sys/", 0) == 0) {
      continue;
    }
    Json message = published.message;
    message.erase("timestamp_s");  // Python's clock was a virtual one of its own, ours is the fakes'
    messages.push_back(Json{{"topic", published.topic}, {"message", message}});
  }
  return messages;
}

TEST(GameWorldComparison, PublishesTheSameMessagesAsThePythonClass) {
  fakes::reset();
  const Json golden = load_golden();
  const double rate_hz = golden.at("rate_hz").get<double>();
  const milliseconds period(std::llround(kMsPerSecond / rate_hz));

  EventLoop loop;
  GameWorld world(loop, BusOptions{}, golden.at("examples"), rate_hz);
  world.start();
  run_for(loop, period / 2);
  for (const Json& step : golden.at("steps")) {
    run_step(loop, world, step, period);
  }

  std::vector<Json> expected = golden.at("messages").get<std::vector<Json>>();
  for (Json& message : expected) {
    message.at("message").erase("timestamp_s");
  }
  const std::vector<Json> actual = world_messages();
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(actual[i], expected[i]) << "message " << i;
  }
}

}  // namespace
}  // namespace ondos::control_station
