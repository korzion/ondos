// Comparison test of the replay tool (CONTRIBUTING, C++ port): the same files went to the Python tool and go to this
// one; the Python output is the golden data. tests/golden/replay/README.md says how it was made.
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/fixture_player.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "replay/replayer.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kSendToleranceS = 0.0025;  // our timers have whole milliseconds, those of Python do not
constexpr double kClockToleranceS = 2e-5;
constexpr milliseconds kStartDelay{300};  // both tools wait this long before the first line
constexpr milliseconds kLongerThanAnyCase{10000};
constexpr milliseconds kDelivery{10};

std::filesystem::path golden_path(const std::string& name) {
  return std::filesystem::path(ONDOS_REPLAY_GOLDEN_DIR) / name;
}

Json read_golden() {
  std::ifstream file(golden_path("python_replay_golden.json"));
  return Json::parse(file);
}

// One case on an empty fake broker, with an observer of every topic.
class Scene {
 public:
  Scene() : observer_(loop, "cs_app", without_announcement()) {
    fakes::reset();
    observer_.subscribe("#", [this](const ReceivedMessage& received) { on_message(received); },
                        ReplayMessages::Accept);
    observer_.connect();
  }

  void go_online(const std::string& program) {
    programs_.push_back(std::make_unique<Bus>(loop, program));
    programs_.back()->connect();
  }

  void run_for(milliseconds duration) {
    loop.call_after(duration, [this] { loop.stop(); });
    loop.run();
  }

  EventLoop loop;
  std::vector<ReceivedMessage> messages;  // JSON only: the connections publish sys/online themselves

 private:
  static BusOptions without_announcement() {
    BusOptions options;
    options.announce_online = false;
    return options;
  }

  void on_message(const ReceivedMessage& received) {
    if (received.message.is_object()) {
      messages.push_back(received);
    }
  }

  Bus observer_;
  std::vector<std::unique_ptr<Bus>> programs_;
};

std::vector<bool> published_retain_flags() {
  std::vector<bool> flags;
  for (const fakes::PublishedMessage& published : fakes::published()) {
    if (published.message.is_object()) {
      flags.push_back(published.is_retained);
    }
  }
  return flags;
}

void expect_messages(const std::vector<Json>& expected, const std::vector<ReceivedMessage>& actual,
                     double timestamp_tolerance_s) {
  const std::vector<bool> retain_flags = published_retain_flags();
  ASSERT_EQ(actual.size(), expected.size());
  ASSERT_EQ(retain_flags.size(), expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    SCOPED_TRACE("message " + std::to_string(i));
    Json message = actual[i].message;
    EXPECT_EQ(actual[i].topic, expected[i].at("topic").get<std::string>());
    EXPECT_EQ(retain_flags[i], expected[i].at("is_retained").get<bool>());
    EXPECT_NEAR(actual[i].t_recv_s - actual[0].t_recv_s, expected[i].at("sent_at_s").get<double>(), kSendToleranceS);
    EXPECT_NEAR(message.at("timestamp_s").get<double>() - actual[0].message.at("timestamp_s").get<double>(),
                expected[i].at("timestamp_offset_s").get<double>(), timestamp_tolerance_s);
    message.erase("timestamp_s");
    EXPECT_EQ(message, expected[i].at("msg"));
  }
}

void compare_replay(const Json& expected) {
  Scene scene;
  for (const Json& program : expected.at("online")) {
    scene.go_online(program.get<std::string>());
  }
  Replayer replayer(scene.loop, BusOptions{}, golden_path(expected.at("recording").get<std::string>()),
                    expected.at("speed").get<double>());
  replayer.start({});
  const Json& later = expected.at("online_later");
  if (!later.is_null()) {
    const milliseconds after(static_cast<std::int64_t>(later.at("after_s").get<double>() * 1000.0));
    scene.loop.call_after(kStartDelay + after,
                          [&scene, program = later.at("program").get<std::string>()] { scene.go_online(program); });
  }
  scene.run_for(kLongerThanAnyCase);

  EXPECT_TRUE(replayer.is_finished());
  EXPECT_EQ(replayer.sent_count(), expected.at("sent").get<std::size_t>());
  EXPECT_EQ(replayer.skipped_count(), expected.at("skipped").get<std::size_t>());
  EXPECT_EQ(replayer.invalid_count(), expected.at("invalid").get<std::size_t>());
  Json first_invalid = Json::array();
  for (const InvalidLine& invalid : replayer.first_invalid_lines()) {
    first_invalid.push_back(Json{{"topic", invalid.topic}, {"line", invalid.line_number}});
  }
  EXPECT_EQ(first_invalid, expected.at("first_invalid"));  // the wording of the reasons differs, see the README
  expect_messages(expected.at("messages").get<std::vector<Json>>(), scene.messages, kClockToleranceS);
}

TEST(ReplayComparison, EveryRecordingIsPlayedAsThePythonToolPlayedIt) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("replay").empty());
  for (const Json& expected : golden.at("replay")) {
    SCOPED_TRACE(expected.at("name").get<std::string>());
    compare_replay(expected);
  }
}

TEST(ReplayComparison, TheFixtureIsPlayedAsThePythonToolPlayedIt) {
  const Json golden = read_golden();
  const Json& expected = golden.at("fixture");
  Scene scene;
  FixturePlayer player(scene.loop, golden_path(expected.at("file").get<std::string>()), BusOptions{});
  EXPECT_EQ(player.play(), expected.at("sent").get<std::size_t>());
  scene.run_for(kDelivery);

  std::vector<Json> expected_json;  // without the sys/online line
  for (const Json& message : expected.at("messages")) {
    if (message.at("msg").is_object()) {
      expected_json.push_back(message);
    }
  }
  // The filled-in timestamp_s is the time of sending, so it has the tolerance of the timers.
  expect_messages(expected_json, scene.messages, kSendToleranceS);
  EXPECT_EQ(fakes::retained(topics::sys_online("vision")), Json(false));
}

}  // namespace
}  // namespace ondos::control_station
