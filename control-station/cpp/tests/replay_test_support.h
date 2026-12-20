// What the replay tests share: a folder per test, an observer of the fake bus and builders for recordings.
#pragma once

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/topic_info.h"

namespace ondos::control_station {

class ReplayTest : public ::testing::Test {
 protected:
  static constexpr double kRecordedStartS = 1764849600.0;
  static constexpr char kFileName[] = "20261204-140500.jsonl";

  void SetUp() override {
    fakes::reset();
    folder_ = std::filesystem::temp_directory_path() / ("ondos_replay_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder_);
    observer_.subscribe("#", [this](const ReceivedMessage& received) { received_.push_back(received); },
                        ReplayMessages::Accept);
    observer_.connect();
  }

  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  // Runs the loop for a virtual time.
  void run_for(std::chrono::milliseconds duration) {
    loop_.call_after(duration, [this] { loop_.stop(); });
    loop_.run();
  }

  static Json header() {
    return Json{{"type", "header"},  {"format_version", 1},           {"game_id", "20261204-140500"},
                {"maze_id", "demo"}, {"mode", "ai"},                  {"start_time_s", kRecordedStartS},
                {"git_commit", nullptr}};
  }

  // A line received at_s after the start of the recording and published at the same time by the topic's real writer.
  static Json line(double at_s, std::string_view topic, Json fields) {
    fields["timestamp_s"] = kRecordedStartS + at_s;
    fields["seq"] = 7;
    fields["version"] = 1;
    fields["writer"] = std::string(find_topic(topic)->writer);
    return Json{{"t_recv_s", kRecordedStartS + at_s}, {"topic", std::string(topic)}, {"msg", std::move(fields)}};
  }

  static Json ball_line(double at_s) {
    return line(at_s, topics::kVisionBall,
                Json{{"x_mm", 1.0},
                     {"y_mm", 2.0},
                     {"vx_mm_s", 0.0},
                     {"vy_mm_s", 0.0},
                     {"is_visible", true},
                     {"is_predicted", false},
                     {"is_on_exit", false},
                     {"frame_age_ms", 20.0},
                     {"meas_x_mm", 1.0},
                     {"meas_y_mm", 2.0}});
  }

  static Json warning_line(double at_s, double intensity_pct = 50.0) {
    return line(at_s, topics::kGameWarning, Json{{"kind", "not_moving"}, {"intensity_pct", intensity_pct}});
  }

  static Json game_state_line(double at_s) {
    return line(at_s, topics::kGameState, Json{{"state", "playing"}, {"mode", "ai"}});
  }

  std::filesystem::path write_recording(const std::vector<Json>& lines, const std::string& name = kFileName) const {
    const std::filesystem::path path = folder_ / name;
    std::ofstream file(path, std::ios::binary);
    file << header().dump() << '\n';
    for (const Json& recorded : lines) {
      file << recorded.dump() << '\n';
    }
    return path;
  }

  [[nodiscard]] std::vector<ReceivedMessage> received_on(std::string_view topic) const {
    std::vector<ReceivedMessage> matching;
    for (const ReceivedMessage& received : received_) {
      if (received.topic == topic) {
        matching.push_back(received);
      }
    }
    return matching;
  }

  // The values of sys/online/replay in the order they arrived.
  [[nodiscard]] std::vector<bool> replay_online_states() const {
    std::vector<bool> states;
    for (const ReceivedMessage& received : received_on(topics::sys_online("replay"))) {
      states.push_back(received.message.get<bool>());
    }
    return states;
  }

  std::filesystem::path folder_;
  EventLoop loop_;
  std::vector<ReceivedMessage> received_;
  Bus observer_{loop_, "cs_app"};
};

}  // namespace ondos::control_station
