// Launcher configuration (IF-03 "Launcher", PORTING.md bus fixes 4 and 6): how each program runs and the hardware
// settings that are set at start. Read from a JSON file; the format is in shared/cpp/launcher/README.md.
#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ondos::launcher {

// The settings of IF-03. Python also covers the TypeScript programs of the Control Station: they run as today,
// before the port.
enum class RunMode { Cpp, Python, Stub, Off };

struct ProgramSetting {
  std::string program;  // runtime program id of IF-03
  RunMode mode = RunMode::Off;
  std::filesystem::path stub_script;  // stub only: the Python script that stands in, relative to the repository
};

struct LauncherConfig {
  std::filesystem::path cpp_folder;  // where the C++ programs are, relative to the repository
  std::string serial_port;           // the bridge's --port (bus fix 6)
  int camera_index = 0;              // Vision's --camera (bus fix 6)
  std::vector<ProgramSetting> programs;  // every program of start_order(), in that order
};

// The fixed start order: the runtime program ids of IF-03, with the Recorder before the app.
const std::vector<std::string_view>& start_order();

std::string_view mode_name(RunMode mode);

// Every problem of a configuration file, each one saying what to change.
class ConfigError : public std::runtime_error {
 public:
  explicit ConfigError(std::vector<std::string> problems);
  [[nodiscard]] const std::vector<std::string>& problems() const;

 private:
  std::vector<std::string> problems_;
};

// Reads and checks a configuration file. Throws ConfigError.
LauncherConfig load_config(const std::filesystem::path& file);

}  // namespace ondos::launcher
