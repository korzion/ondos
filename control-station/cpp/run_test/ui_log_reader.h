// Reads the log that the app writes for the tests (ONDOS_UI_LOG, app/ui_log.h).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "run_test/button_table.h"

namespace ondos::control_station::requirement_tests {

// The lines so far; empty if the app has not made the file yet. The app may still be writing the last line, so a
// broken last line is left out. Throws std::runtime_error for any other broken line.
std::vector<Json> read_ui_log(const std::filesystem::path& file);

// The buttons the app showed enabled at a moment: the latest line of the game panel and of the top bar together.
// No value while one of them has not logged yet.
std::optional<ButtonSet> enabled_buttons_at(const std::vector<Json>& log, double moment_s);

struct Click {
  double t_s = 0.0;     // the app's now_s(), just before it sends the command
  std::string command;  // the cs/command name of the pressed button
};

// Every click from start_s to end_s, in order.
std::vector<Click> clicks_between(const std::vector<Json>& log, double start_s, double end_s);

struct BannerChange {
  double t_s = 0.0;
  bool is_on = false;
};

// Every time the app turned the banner on or off from start_s to end_s, in order.
std::vector<BannerChange> banner_changes(const std::vector<Json>& log, const std::string& banner, double start_s,
                                         double end_s);

}  // namespace ondos::control_station::requirement_tests
