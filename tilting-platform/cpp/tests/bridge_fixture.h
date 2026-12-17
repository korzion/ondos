// The bridge with the fakes of shared/cpp (EventLoop with virtual time, clock, in-process Bus) and a fake serial port,
// and the programs that write its inputs, so the real checks of the Bus run on every input.
#pragma once

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "fake_serial_link.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "platform_bridge.h"

namespace ondos::bridge {

// Runs what is queued (the messages the buses delivered), not the timers.
inline void run_queued(EventLoop& loop) {
  loop.post([&loop] { loop.stop(); });
  loop.run();
}

// Runs the loop for a virtual time; it takes no real time.
inline void run_for(EventLoop& loop, std::chrono::milliseconds duration) {
  loop.call_after(duration, [&loop] { loop.stop(); });
  loop.run();
}

// A program that writes topics the bridge reads (game_manager, auto_controller, cs_app, replay).
class FakeWriter {
 public:
  FakeWriter(EventLoop& loop, std::string program) : bus_(loop, program), program_(std::move(program)) {
    bus_.connect();
  }

  // The message with the envelope of this program, stamped age_ms in the past (an old message is published as it is,
  // with publish_raw).
  void send(std::string_view topic, Json fields, double age_ms = 0.0) {
    Json message = std::move(fields);
    message["timestamp_s"] = now_s() - age_ms / 1000.0;
    message["seq"] = next_seq_[std::string(topic)]++;
    message["version"] = 1;
    message["writer"] = program_;
    bus_.publish_raw(topic, message);
  }

  template <typename Message>
  void send_message(const Message& message, double age_ms = 0.0) {
    send(MessageTraits<Message>::topic, message_fields(message), age_ms);
  }

 private:
  Bus bus_;
  std::string program_;
  std::map<std::string, std::uint64_t> next_seq_;
};

// A folder of its own under the temporary folder, removed with the object.
class TempFolder {
 public:
  TempFolder() {
    std::random_device random;
    path_ = std::filesystem::temp_directory_path() / ("ondos_bridge_test_" + std::to_string(random()));
    std::filesystem::create_directories(path_);
  }
  ~TempFolder() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  TempFolder(const TempFolder&) = delete;
  TempFolder& operator=(const TempFolder&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

// The messages the bridge published on a topic, with their envelope.
inline std::vector<Json> published_on(std::string_view topic) {
  std::vector<Json> messages;
  for (const auto& published : fakes::published()) {
    if (published.topic == topic) {
      messages.push_back(published.message);
    }
  }
  return messages;
}

inline msg::GameState game_state_message(msg::State state, msg::Mode mode,
                                         std::optional<std::string> maze_id = "m1") {
  msg::GameState game_state;
  game_state.state = state;
  game_state.mode = mode;
  game_state.maze_id = std::move(maze_id);
  return game_state;
}

class PlatformBridgeTest : public ::testing::Test {
 protected:
  static constexpr const char* kPortName = "COM5";

  void SetUp() override {
    fakes::reset();
    bridge_bus_.connect();
  }

  [[nodiscard]] std::filesystem::path variables_file() const {
    return folder_.path() / "config" / "bridge_config.json";
  }

  [[nodiscard]] PlatformBridgeConfig make_config() const {
    PlatformBridgeConfig config;
    config.port_name = kPortName;
    config.variables_file = variables_file();
    return config;
  }

  void make_bridge(PlatformBridgeConfig config) {
    bridge_ = std::make_unique<PlatformBridge>(loop_, bridge_bus_, std::move(config), ports_.opener());
  }

  void start_bridge() {
    make_bridge(make_config());
    bridge_->start();
    run_queued();
  }

  void run_queued() { bridge::run_queued(loop_); }
  void run_for(std::chrono::milliseconds duration) { bridge::run_for(loop_, duration); }

  // ---- inputs, each delivered to the bridge
  void send_game_state(msg::State state, msg::Mode mode, double age_ms = 0.0,
                       std::optional<std::string> maze_id = "m1") {
    game_manager_.send_message(game_state_message(state, mode, std::move(maze_id)), age_ms);
    run_queued();
  }

  void send_ai_target(double x_deg, double y_deg, const std::string& maze_id = "m1") {
    msg::AiTargetTilt target;
    target.target_tilt_x_deg = x_deg;
    target.target_tilt_y_deg = y_deg;
    target.model_version = "test";
    target.maze_id = maze_id;
    auto_controller_.send_message(target);
    run_queued();
  }

  void send_control_target(double x_deg, double y_deg, const std::string& maze_id = "m1") {
    msg::ControlTargetTilt target;
    target.target_tilt_x_deg = x_deg;
    target.target_tilt_y_deg = y_deg;
    target.maze_id = maze_id;
    auto_controller_.send_message(target);
    run_queued();
  }

  void send_warning(msg::WarningKind kind, double intensity_pct) {
    msg::GameWarning warning;
    warning.kind = kind;
    warning.intensity_pct = intensity_pct;
    game_manager_.send_message(warning);
    run_queued();
  }

  void send_command(msg::Command command, std::optional<std::string> request_id = std::nullopt) {
    msg::CsCommand message;
    message.cmd = command;
    message.request_id = std::move(request_id);
    if (command == msg::Command::kSetMode) {
      message.mode = msg::Mode::kAi;  // required for set_mode
    }
    if (command == msg::Command::kSetTarget) {
      message.target_cell = Cell{1, 1};  // required for set_target
    }
    if (command == msg::Command::kReplay) {
      message.file = "recording.jsonl";  // required for replay
      message.speed = 1.0;
    }
    cs_app_.send_message(message);
    run_queued();
  }

  void send_variables(std::string_view key, Json values) {
    cs_app_.send(topics::cs_variables(key), std::move(values));
    run_queued();
  }

  // ---- what the bridge wrote to the port, as packet names, since the last call
  std::vector<std::string> take_sent() { return names_of(ports_.take_written()); }

  EventLoop loop_;
  Bus bridge_bus_{loop_, "bridge"};
  FakeWriter game_manager_{loop_, "game_manager"};
  FakeWriter auto_controller_{loop_, "auto_controller"};
  FakeWriter cs_app_{loop_, "cs_app"};
  FakeWriter replay_{loop_, "replay"};
  FakeSerialPorts ports_;
  TempFolder folder_;
  std::unique_ptr<PlatformBridge> bridge_;  // last: destroyed first
};

}  // namespace ondos::bridge
