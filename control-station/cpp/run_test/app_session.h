// The programs of a test that reads the app's UI log: the broker, the Control Station app and, for some tests, the
// real GameManager.
//
// ASSUMPTION: not in the design document (rule 9): the tests start these themselves, so they run with one command
// (recorded in #90). The app is always a new one, so its log and its state are the test's own (recorded in #334).
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "child_process.h"
#include "ondos/bus.h"
#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

// A path relative to control-station/, as params.json gives it.
std::filesystem::path module_path(const std::string& relative);

// The retained topics of a game: game/state, vision/maze and plan/distance_map.
std::vector<std::string> retained_game_topics();

// A station program connected to the broker. The destructor asks it to stop and kills it if it does not.
class StationProgram {
 public:
  // Throws std::runtime_error if the program cannot start. log_file gets what it prints.
  StationProgram(const std::filesystem::path& executable, const BusOptions& broker,
                 const std::filesystem::path& log_file);
  ~StationProgram();
  StationProgram(const StationProgram&) = delete;
  StationProgram& operator=(const StationProgram&) = delete;
  StationProgram(StationProgram&&) = delete;
  StationProgram& operator=(StationProgram&&) = delete;

  [[nodiscard]] bool is_running();

 private:
  launcher::ChildProcess process_;
};

class AppSession {
 public:
  // The retained topics are cleared before the app starts, so it shows nothing old, and again after it has stopped.
  AppSession(TestContext& t, BusOptions broker, std::filesystem::path ui_log, std::vector<std::string> retained_topics);
  // Stops the app, then the broker if start() started it.
  ~AppSession();
  AppSession(const AppSession&) = delete;
  AppSession& operator=(const AppSession&) = delete;
  AppSession(AppSession&&) = delete;
  AppSession& operator=(AppSession&&) = delete;

  // Starts the broker unless one runs, then the app, and waits until the app is connected. False, after a FAIL line,
  // if a station program already runs. Throws std::runtime_error if the broker or the app does not come up.
  bool start();

  // False after somebody closed the app's window or the app crashed.
  [[nodiscard]] bool is_app_running();

  std::unique_ptr<StationProgram> start_game_manager();

 private:
  void start_broker_if_needed();
  std::vector<std::string> running_programs();
  void start_app();

  TestContext& t_;
  BusOptions broker_;
  std::filesystem::path ui_log_;
  std::vector<std::string> retained_topics_;
  std::unique_ptr<launcher::ChildProcess> broker_process_;  // empty if a broker ran already
  std::unique_ptr<StationProgram> app_;
};

// GameManager's first game/state enables game buttons, so from then on the app shows this GameManager (or the stand-in
// for it). Waits for that; false, after a FAIL line, if it does not happen.
bool check_app_sees_game_manager(TestContext& t, const std::filesystem::path& ui_log);

}  // namespace ondos::control_station::requirement_tests
