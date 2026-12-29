// Comparison test of ReplayController: the C++ class gets the same calls at the same times as the real TypeScript
// class and has to show the same texts, allow the same buttons and send the same commands (CONTRIBUTING, "Comparison
// test"). The TypeScript output is in golden/replay_controller.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "app/replay_controller.h"
#include "cs_app_test_support.h"
#include "ondos/clock.h"

namespace ondos::control_station {
namespace {

constexpr char kFileName[] = "20261204-140500.jsonl";
constexpr double kMsPerS = 1000.0;

std::string golden_folder() { return std::string(ONDOS_GOLDEN_DIR) + "/replay_controller"; }

Json load_golden() {
  const std::string path = golden_folder() + "/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// The texts that differ on purpose: the tool is no npm script any more, and a mode has the name of the design.
Json in_cpp_words(Json expected) {
  const std::pair<std::string, std::string> messages[] = {
      {"Waiting for the replay tool (npm run replay)", "Waiting for the replay tool"},
      {"The replay tool did not start: is npm run replay running?", "The replay tool did not start: is it running?"}};
  for (const auto& [typescript, cpp] : messages) {
    if (expected.at("message") == typescript) {
      expected["message"] = cpp;
    }
  }
  std::string state = expected.at("recorded_state");
  const std::string mode = " · ai · ";
  if (const std::size_t at = state.find(mode); at != std::string::npos) {
    expected["recorded_state"] = state.replace(at, mode.size(), " · AI · ");
  }
  return expected;
}

// One scenario: the app's parts and the replay tool's place on the bus.
class Player {
 public:
  Player() {
    app_bus_.connect();
    run_for(loop_, std::chrono::milliseconds{1});
    start_s_ = now_s();
  }

  void step(const Json& step) {
    wait_until(step[0].get<int>());
    const std::string kind = step[1];
    if (kind == "open") {
      controller_.open(kFileName);
    } else if (kind == "play") {
      controller_.play(step[2].get<double>());
    } else if (kind == "pause") {
      controller_.pause();
    } else if (kind == "stop") {
      controller_.stop();
    } else if (kind == "bus") {
      fakes::set_broker_up(step[2].get<bool>());
    } else if (step[2].get<bool>()) {
      replay_tool_.connect();
    } else {
      replay_tool_.close();
    }
  }

  // What the panel shows, in the shape of the golden "expected" entries.
  Json shown() {
    return {{"message", controller_.message()},
            {"position", controller_.position_text()},
            {"recorded_state", controller_.recorded_state_text()},
            {"can_play", controller_.can_play()},
            {"can_pause", controller_.can_pause()},
            {"can_stop", controller_.can_stop()},
            {"is_banner_on", top_bar_.is_banner_on(Banner::kReplay)},
            {"sent", new_commands()}};
  }

  void wait_until(int t_ms) {
    const auto elapsed = std::chrono::milliseconds{std::llround((now_s() - start_s_) * kMsPerS)};
    const std::chrono::milliseconds left = std::chrono::milliseconds{t_ms} - elapsed;
    if (left.count() > 0) {
      run_for(loop_, left);
    }
  }

 private:
  // The commands sent since the last call: [cmd], or [cmd, file, speed] for replay.
  Json new_commands() {
    Json commands = Json::array();
    std::size_t index = 0;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic != topics::kCsCommand || index++ < command_count_) {
        continue;
      }
      const Json& message = published.message;
      Json command = Json::array({message.at("cmd")});
      if (message.at("cmd") == "replay") {
        command.push_back(message.at("file"));
        command.push_back(message.at("speed"));
      }
      commands.push_back(command);
    }
    command_count_ = index;
    return commands;
  }

  FakeBrokerReset reset_;
  EventLoop loop_;
  Bus app_bus_{loop_, "cs_app"};
  Bus replay_tool_{loop_, "replay"};
  UiLog ui_log_{TestLog()};
  CommandSender sender_{app_bus_};
  GamePanel game_panel_{app_bus_, sender_, ui_log_};
  TopBar top_bar_{loop_, app_bus_, sender_, ui_log_};
  ReplayController controller_{loop_, app_bus_, game_panel_, top_bar_, golden_folder()};
  double start_s_ = 0.0;
  std::size_t command_count_ = 0;
};

TEST(ReplayControllerComparisonTest, ShowsAndSendsWhatTheTypeScriptPanelDid) {
  const Json golden = load_golden();
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    Player player;
    std::size_t check = 0;
    for (const Json& step : scenario.at("steps")) {
      if (step[1] != "check") {
        player.step(step);
        continue;
      }
      player.wait_until(step[0].get<int>());
      EXPECT_EQ(player.shown(), in_cpp_words(scenario.at("expected").at(check))) << "at " << step[0] << " ms";
      ++check;
    }
    EXPECT_EQ(check, scenario.at("expected").size());
  }
}

}  // namespace
}  // namespace ondos::control_station
