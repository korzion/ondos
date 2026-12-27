// The parts of E-T3 that need no broker and no window (#334): its input files and the rules for a press.
#include <gtest/gtest.h>

#include <exception>
#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/topics.h"
#include "run_test/button_table.h"
#include "run_test/e_t3_presses.h"
#include "run_test/fixture_lines.h"
#include "run_test/request_ids.h"
#include "run_test/test_inputs.h"
#include "run_test_support.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr double kClickS = 100.0;
constexpr double kMaxDelayMs = 100.0;

const Press kSetModeAi{msg::State::kSetup, "set_mode", "ai"};
const Press kStart{msg::State::kReady, "start", std::nullopt};

Json command_message(const std::string& cmd, const Json& mode = nullptr, const std::string& request_id = "cs-1-0") {
  return {{"timestamp_s", kClickS}, {"seq", 0},          {"version", 1},     {"writer", "cs_app"},
          {"cmd", cmd},             {"mode", mode},      {"file", nullptr},  {"speed", nullptr},
          {"target_cell", nullptr}, {"request_id", request_id}};
}

class EditedPresses : public EditedFixture {
 protected:
  EditedPresses() : EditedFixture("E-T3") {}

  // What load_press_inputs says about a presses.json with this one press.
  std::string press_problem(const std::string& press) {
    write_text(folder_ / "presses.json", R"({"presses":[)" + press + "]}");
    try {
      load_press_inputs(context_in(folder_));
    } catch (const std::exception& error) {
      return error.what();
    }
    return "";
  }
};

TEST(Presses, OfTheFixtureAreAllowedAndCoverEveryButton) {
  const PressInputs inputs = load_press_inputs(context_in(fixture_folder("E-T3")));
  EXPECT_TRUE(presses_not_allowed(inputs.presses).empty());
  EXPECT_TRUE(message_problems(inputs.maze_lines).empty());
  ButtonSet pressed;
  for (const Press& press : inputs.presses) {
    pressed.insert(press.command);
  }
  ButtonSet buttons;
  for (const msg::State state : {msg::State::kSetup, msg::State::kReady, msg::State::kPlaying, msg::State::kPaused,
                                 msg::State::kFinished, msg::State::kEStop}) {
    buttons.merge(expected_buttons(state, true));
  }
  EXPECT_EQ(pressed, buttons);
}

TEST(Presses, NameTheOnesThatAreGreyedOut) {
  const std::vector<Press> presses{kStart, {msg::State::kReady, "pause", std::nullopt}};
  EXPECT_EQ(presses_not_allowed(presses), std::vector<std::string>{"press 2 pause in ready"});
}

TEST_F(EditedPresses, SayWhatIsWrong) {
  EXPECT_NE(press_problem(R"({"state":"dancing","press":"start"})").find("unknown state"), std::string::npos);
  EXPECT_NE(press_problem(R"({"state":"setup","press":"set_mode"})").find("needs a mode"), std::string::npos);
  EXPECT_NE(press_problem(R"({"state":"setup","press":"set_mode","mode":"fast"})").find("needs a mode"),
            std::string::npos);
  EXPECT_NE(press_problem(R"({"state":"ready","press":"start","mode":"ai"})").find("needs a mode"),
            std::string::npos);
  EXPECT_NE(press_problem("").find("no presses"), std::string::npos);
  EXPECT_EQ(press_problem(R"({"state":"ready","press":"start"})"), "");
}

TEST_F(EditedPresses, TakeTheMazeIdFromTheMaze) {
  std::vector<FixtureLine> lines = read_fixture_lines(context_in(folder_), "maze.jsonl");
  for (FixtureLine& line : lines) {
    if (line.topic == topics::kVisionMaze) {
      line.message["maze_id"] = "other";
    }
  }
  write_fixture_lines(folder_ / "maze.jsonl", lines);
  const PressInputs inputs = load_press_inputs(context_in(folder_));
  EXPECT_EQ(inputs.game_state.at("maze_id"), "other");
  EXPECT_EQ(message_on(inputs.maze_lines, topics::kPlanRoute, "maze.jsonl").at("maze_id"), "other");
}

TEST(Clicks, AreFoundBetweenTwoTimes) {
  const std::vector<Json> log{Json::parse(R"({"t_s":1.0,"kind":"click","command":"stop"})"),
                              Json::parse(R"({"t_s":2.0,"kind":"buttons","panel":"top_bar","enabled":[]})"),
                              Json::parse(R"({"t_s":3.0,"kind":"click","command":"pause"})")};
  const std::vector<Click> clicks = clicks_between(log, 1.5, 3.0);
  ASSERT_EQ(clicks.size(), 1U);
  EXPECT_EQ(clicks.front().command, "pause");
}

TEST(CommandOfClick, HasTheSamePlaceAsTheClick) {
  const std::vector<Click> clicks{{1.0, "resume"}, {2.0, "stop"}};
  const ReceivedCommand resume{1.01, command_message("resume")};
  const ReceivedCommand stop{1.999, command_message("stop")};  // a little before its click: the clocks differ
  const auto found = command_of_click(clicks[1], clicks, {resume, stop});
  ASSERT_TRUE(found);
  EXPECT_EQ(found->message.at("cmd"), "stop");
  EXPECT_FALSE(command_of_click(clicks[1], clicks, {resume}));
}

TEST(CommandProblems, AreNoneForTheRightCommand) {
  EXPECT_TRUE(command_problems(kSetModeAi, command_message("set_mode", "ai")).empty());
  EXPECT_TRUE(command_problems(kStart, command_message("start")).empty());
}

TEST(CommandProblems, NameTheWrongFields) {
  EXPECT_EQ(command_problems(kSetModeAi, command_message("set_mode", "glove")),
            std::vector<std::string>{R"(mode is "glove", expected "ai")"});
  Json message = command_message("pause");
  message["writer"] = "replay";
  message["request_id"] = nullptr;
  EXPECT_EQ(command_problems(kStart, message),
            (std::vector<std::string>{R"(cmd is "pause", expected "start")",
                                      R"(writer is "replay", expected "cs_app")", "no request_id"}));
}

TEST(RequestIds, MustDiffer) {
  const Json first = command_message("start", nullptr, "cs-1-0");
  const Json second = command_message("pause", nullptr, "cs-1-1");
  EXPECT_TRUE(repeated_request_ids({first, second}).empty());
  EXPECT_EQ(repeated_request_ids({first, second, first}), std::vector<std::string>{"cs-1-0"});
}

TEST(Delay, IsAtMostTheLimitAndAtMostTheClockDifferenceBelowZero) {
  const auto is_ok = [](double delay_ms) {
    return check_delay(kClickS, kClickS + delay_ms / kMsPerS, kMaxDelayMs).is_ok;
  };
  EXPECT_TRUE(is_ok(100.0));
  EXPECT_FALSE(is_ok(100.1));
  EXPECT_TRUE(is_ok(-20.0));
  EXPECT_FALSE(is_ok(-20.1));
}

TEST(Delay, SaysWhyItIsBelowZero) {
  EXPECT_EQ(check_delay(kClickS, kClickS - 0.00004, kMaxDelayMs).detail, "0.0 ms");
  EXPECT_NE(check_delay(kClickS, kClickS - 0.003, kMaxDelayMs).detail.find("clocks differ"), std::string::npos);
  EXPECT_NE(check_delay(kClickS, kClickS - 0.050, kMaxDelayMs).detail.find("another click"), std::string::npos);
}

}  // namespace
}  // namespace ondos::control_station::requirement_tests
