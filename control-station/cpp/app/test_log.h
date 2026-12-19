// A test log of the app (E-T1 draw log, E-T2…E-T5 and E-T16 UI log, E-T6 health log, E-T9 camera log, E-T14 twin
// log). The test runner starts the app with the log's environment variable set to a file path; without it the log is
// off and writes nothing. The file is emptied when the app starts. Each line is one JSON object with no prefix,
// flushed at once so the test can read the file while the app runs. Test logs never go to stdout.
#pragma once

#include <filesystem>
#include <fstream>
#include <optional>

#include "ondos/json.h"

namespace ondos::control_station {

class TestLog {
 public:
  // Off: writes nothing.
  TestLog() = default;
  // On: empties the file at path. Throws std::runtime_error if the file cannot be opened.
  explicit TestLog(const std::filesystem::path& path);

  // On when the environment variable names a file, off when it is unset or empty.
  static TestLog from_environment(const char* variable_name);

  [[nodiscard]] bool is_on() const;

  // Throws std::runtime_error when the line cannot be written; a test log that loses lines would fail its test later
  // for the wrong reason.
  void write_line(const Json& line);

 private:
  std::optional<std::ofstream> file_;
};

}  // namespace ondos::control_station
