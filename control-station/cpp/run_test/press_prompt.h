// Asks a person to press a button of the app and waits for the click in the UI log.
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

#include "run_test/app_session.h"
#include "run_test/stand_in_loop.h"
#include "run_test/ui_log_reader.h"

namespace ondos::control_station::requirement_tests {

// Prints ">>> 2/5: <what>" under a line that shows where a new prompt starts.
void print_prompt(std::size_t number, std::size_t count, const std::string& what);

class PressPrompt {
 public:
  PressPrompt(AppSession& session, std::filesystem::path ui_log, double press_timeout_s);

  // Prints ">>> 2/5: <before>press Start". before is what the person does first, or empty.
  void ask(std::size_t number, std::size_t count, const std::string& before, const std::string& command) const;

  // The first click on the button after asked_s; no value after press_timeout_s or when the app closed. A click on
  // another button is reported and skipped, so a slip of the person does not fail the app's test.
  // ASSUMPTION: not in the design document (rule 9, recorded in #90).
  std::optional<Click> wait_for_press(double asked_s, const std::string& command);

  // Why wait_for_press gave no value.
  [[nodiscard]] std::string missing_press_detail();

 private:
  AppSession& session_;
  std::filesystem::path ui_log_;
  double press_timeout_s_;
};

// What a missing click or command could also come from: the app closed, or the test lost its connection.
void check_ran_to_the_end(TestContext& t, AppSession& session, const StandInLoop& stand_ins);

}  // namespace ondos::control_station::requirement_tests
