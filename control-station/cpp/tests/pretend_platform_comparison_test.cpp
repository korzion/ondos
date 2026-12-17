// Comparison test of PretendPlatform: the C++ class gets the inputs of the real Python class and has to publish
// the same messages (CONTRIBUTING, "Comparison test"). The Python output is in golden/pretend_platform.
#include "fixtures/pretend_platform.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using test_support::platform_messages;
using test_support::run_for;

constexpr double kMsPerSecond = 1000.0;
constexpr milliseconds kHalfPeriod{10};  // keeps the clock away from the ticks, see pretend_platform_test.cpp

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/pretend_platform/python_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

msg::Writer read_writer(const std::string& text) {
  msg::Writer writer{};
  if (!msg::from_string(text, writer)) {
    throw std::runtime_error("unknown writer in the golden steps: " + text);
  }
  return writer;
}

// Does what the step says, then lets its ticks pass.
void run_step(EventLoop& loop, PretendPlatform& platform, const Json& step, milliseconds period) {
  const std::string action = step.at("action");
  if (action == "confirm") {
    platform.confirm(read_writer(step.at("writer")));
  } else if (action == "release") {
    platform.release();
  } else if (action != "none") {
    throw std::runtime_error("unknown action in the golden steps: " + action);
  }
  run_for(loop, step.at("ticks").get<int>() * period);
}

// A message that has the timestamp of the one before it was sent with it (the replayed copy of a live message).
std::vector<bool> shares_timestamp_with_previous(const std::vector<Json>& messages) {
  std::vector<bool> shares;
  for (std::size_t i = 1; i < messages.size(); ++i) {
    shares.push_back(messages[i].at("timestamp_s") == messages[i - 1].at("timestamp_s"));
  }
  return shares;
}

TEST(PretendPlatformComparison, PublishesTheSameMessagesAsThePythonClass) {
  fakes::reset();
  const Json golden = load_golden();
  const double rate_hz = golden.at("rate_hz").get<double>();
  const milliseconds period(std::llround(kMsPerSecond / rate_hz));

  EventLoop loop;
  PretendPlatform platform(loop, BusOptions{}, golden.at("msg"), rate_hz);
  platform.start();
  run_for(loop, kHalfPeriod);
  for (const Json& step : golden.at("steps")) {
    run_step(loop, platform, step, period);
  }

  const std::vector<Json> expected = golden.at("messages").get<std::vector<Json>>();
  const std::vector<Json> actual = platform_messages();
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    Json expected_message = expected[i];
    Json actual_message = actual[i];
    expected_message.erase("timestamp_s");  // Python's clock is the laptop's, ours is virtual
    actual_message.erase("timestamp_s");
    EXPECT_EQ(actual_message, expected_message) << "message " << i;
  }
  EXPECT_EQ(shares_timestamp_with_previous(actual), shares_timestamp_with_previous(expected));
}

}  // namespace
}  // namespace ondos::control_station
