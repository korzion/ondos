#include "run_test/press_prompt.h"

#include <iostream>
#include <map>
#include <utility>
#include <vector>

#include "ondos/clock.h"
#include "run_test/test_inputs.h"
#include "run_test/wait_until.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kSeparator[] = "  ------------------------------------------------------------";

// The text on the button (app/game_panel.cpp, app/top_bar.cpp).
std::string button_text(const std::string& command) {
  static const std::map<std::string, std::string> texts{
      {"set_mode", "Set mode"},
      {"start", "Start"},
      {"pause", "Pause"},
      {"resume", "Resume"},
      {"stop", "Stop"},
      {"new_game", "New game"},
      {"clear_e_stop", "Clear E-stop"},
      {"read_maze", "Read maze"},
      {"calibrate_camera", "Calibrate camera"},
      {"calibrate_glove", "Calibrate glove"},
      {"e_stop", "E-STOP"},
      {"set_target", "a cell of the maze"},  // never asked for, but a person can click there by mistake
  };
  const auto found = texts.find(command);
  return found == texts.end() ? command : found->second;
}

}  // namespace

void print_prompt(std::size_t number, std::size_t count, const std::string& what) {
  std::cout << kSeparator << "\n  >>> " << number << "/" << count << ": " << what << std::endl;
}

PressPrompt::PressPrompt(AppSession& session, std::filesystem::path ui_log, double press_timeout_s)
    : session_(session), ui_log_(std::move(ui_log)), press_timeout_s_(press_timeout_s) {}

void PressPrompt::ask(std::size_t number, std::size_t count, const std::string& before,
                      const std::string& command) const {
  print_prompt(number, count, before + "press " + button_text(command));
}

std::optional<Click> PressPrompt::wait_for_press(double asked_s, const std::string& command) {
  std::optional<Click> found;
  std::size_t seen = 0;
  const auto is_pressed = [&] {
    const std::vector<Click> clicks = clicks_between(read_ui_log(ui_log_), asked_s, now_s());
    for (; seen < clicks.size() && !found; ++seen) {
      if (clicks[seen].command == command) {
        found = clicks[seen];
        std::cout << "      OK, got " << button_text(command) << std::endl;
      } else {
        std::cout << "      that was " << button_text(clicks[seen].command) << ", still waiting for "
                  << button_text(command) << std::endl;
      }
    }
    return found.has_value();
  };
  wait_until([&] { return is_pressed() || !session_.is_app_running(); }, to_ms(press_timeout_s_));
  return found;
}

std::string PressPrompt::missing_press_detail() {
  if (!session_.is_app_running()) {
    return "the app closed";
  }
  return "not pressed within " + short_text(press_timeout_s_) + " s";
}

void check_ran_to_the_end(TestContext& t, AppSession& session, const StandInLoop& stand_ins) {
  const bool is_app_running = session.is_app_running();
  t.check("the app ran until the end of the test", is_app_running,
          is_app_running ? "" : "it closed; its output is in out/test-app-output.txt");
  const std::string problem = stand_ins.problem();
  t.check("the test stayed connected to the broker", problem.empty(), problem);
}

}  // namespace ondos::control_station::requirement_tests
