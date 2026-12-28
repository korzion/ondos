// Comparison test of Vision's command rules (#300, CONTRIBUTING, C++ port).
//
// The Python is_vision_command answered for every command name, and is_command_allowed for both Vision commands
// without a game/state and with a game/state of every state at ages around GAME_STATE_MAX_AGE_MS
// (golden/command_rules/python_command_rules_golden.json, see the README next to it). The C++ functions get the same
// inputs, with the same envelope timestamp_s and now_s, and must give the same answers.
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <optional>
#include <string>

#include "ondos/json.h"
#include "ondos/vision/command_rules.h"

namespace ondos::vision::tests {
namespace {

constexpr std::size_t kCommandCount = 16;  // every command of IF-07
constexpr std::size_t kCaseCount = 110;    // as in the README: a golden file cut short must not pass

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/command_rules/python_command_rules_golden.json");
    return Json::parse(input);
  }();
  return data;
}

msg::Command command_of(const Json& name) {
  msg::Command cmd{};
  EXPECT_TRUE(msg::from_string(name.get<std::string>(), cmd)) << name;
  return cmd;
}

std::optional<Delivered<msg::GameState>> game_state_of(const Json& golden_case) {
  if (golden_case.at("state").is_null()) {
    return std::nullopt;
  }
  Delivered<msg::GameState> delivered;
  EXPECT_TRUE(msg::from_string(golden_case.at("state").get<std::string>(), delivered.message.state));
  delivered.envelope.writer = "game_manager";
  delivered.envelope.timestamp_s = golden_case.at("timestamp_s").get<double>();
  return delivered;
}

TEST(VisionCommandRulesComparison, SameVisionCommandsAsPython) {
  const Json& python = golden().at("is_vision_command");
  ASSERT_EQ(python.size(), kCommandCount);
  for (const auto& item : python.items()) {
    if (command_of(item.key()) == msg::Command::kSetTarget) {
      continue;  // known difference: only the C++ Vision has the target selection (#308)
    }
    EXPECT_EQ(is_vision_command(command_of(item.key())), item.value().get<bool>()) << item.key();
  }
}

TEST(VisionCommandRulesComparison, SameAnswersAsPython) {
  const Json& cases = golden().at("cases");
  ASSERT_EQ(cases.size(), kCaseCount);
  for (const Json& golden_case : cases) {
    const bool is_allowed = is_command_allowed(command_of(golden_case.at("cmd")), game_state_of(golden_case),
                                               golden_case.at("now_s").get<double>());
    EXPECT_EQ(is_allowed, golden_case.at("allowed").get<bool>()) << golden_case.dump();
  }
}

}  // namespace
}  // namespace ondos::vision::tests
