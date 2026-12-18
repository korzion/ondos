// What the Recorder tests share: a folder per test, a clock the test sets, and builders for bus messages.
#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/json.h"
#include "ondos/topic_info.h"
#include "recorder/recorder.h"

namespace ondos::control_station {

class RecorderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = std::filesystem::temp_directory_path() /
              (std::string("ondos_recorder_") + std::to_string(std::random_device{}()) + "_" +
               info->test_suite_name() + "_" + info->name());
    std::filesystem::remove_all(folder_);
    std::filesystem::create_directories(folder_);
    settings_.recording_folder = folder_ / "recordings";
  }

  void TearDown() override {
    recorder_.reset();
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  // Recorder with the settings of the test; the clock is clock_s_.
  Recorder& make_recorder() {
    recorder_ = std::make_unique<Recorder>(settings_, [this] { return clock_s_; }, [this] { ++resubscribe_count_; });
    return *recorder_;
  }

  // Delivers a message at time t_recv_s; the clock of the Recorder shows that time.
  void deliver(std::string_view topic, const Json& msg, double t_recv_s) {
    clock_s_ = t_recv_s;
    recorder_->on_message(topic, msg, t_recv_s);
  }

  // A message as the Bus delivers it: the topic's fields and the envelope. Every call gets a new seq.
  Json with_envelope(Json fields, std::string_view topic, double timestamp_s) {
    fields["timestamp_s"] = timestamp_s;
    fields["seq"] = ++seq_;
    fields["version"] = 1;
    fields["writer"] = find_topic(topic)->writer;
    return fields;
  }

  Json game_state(const std::string& state, const std::string& game_id, double timestamp_s,
                  const std::string& maze_id = "demo") {
    return with_envelope(Json{{"state", state}, {"mode", "glove"}, {"game_id", game_id}, {"maze_id", maze_id}},
                         "game/state", timestamp_s);
  }

  Json maze(const std::string& maze_id, double timestamp_s) {
    return with_envelope(Json{{"maze_id", maze_id}, {"rows", 2}, {"cols", 2}}, "vision/maze", timestamp_s);
  }

  Json ball(double x_mm, double timestamp_s) {
    return with_envelope(Json{{"x_mm", x_mm}, {"y_mm", 20.0}}, "vision/ball", timestamp_s);
  }

  [[nodiscard]] std::filesystem::path recording_path(const std::string& file_name) const {
    return settings_.recording_folder / file_name;
  }

  // Every line of a recording file, as JSON; the header is the first.
  static std::vector<Json> read_json_lines(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<Json> lines;
    for (std::string text; std::getline(input, text);) {
      lines.push_back(Json::parse(text));
    }
    return lines;
  }

  // The topics of a recording file after its header, in order.
  static std::vector<std::string> topics_of(const std::filesystem::path& path) {
    std::vector<std::string> topics;
    const std::vector<Json> lines = read_json_lines(path);
    for (std::size_t i = 1; i < lines.size(); ++i) {
      topics.push_back(lines[i].at("topic").get<std::string>());
    }
    return topics;
  }

  std::filesystem::path folder_;
  RecorderSettings settings_;
  double clock_s_ = 1000.0;
  int resubscribe_count_ = 0;
  std::uint64_t seq_ = 0;
  std::unique_ptr<Recorder> recorder_;
};

}  // namespace ondos::control_station
