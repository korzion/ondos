// Notices when the launcher configuration file is saved again while the station runs (#401, PORTING.md bus fix 6).
//
// Polled by the launcher's one thread: it looks at the file's modification time, and reads the file once the time
// has stayed the same for kSettleTime, because an editor may write a file in more than one step. A file that exists
// but cannot be opened, because an editor or a virus scanner holds it (Windows), is tried again at each poll for
// kLockedTime before its problem is reported.
#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "launcher_config.h"

namespace ondos::launcher {

// What the watcher read: the new configuration, or the problems of the file (each one saying what to change).
struct ConfigReading {
  std::optional<LauncherConfig> config;
  std::vector<std::string> problems;
};

class ConfigWatcher {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::milliseconds kSettleTime{500};
  static constexpr std::chrono::milliseconds kLockedTime{5000};

  // Takes the file's modification time now as the time of the configuration the station runs with.
  explicit ConfigWatcher(std::filesystem::path file);

  [[nodiscard]] const std::filesystem::path& file() const { return file_; }

  // What the file says once it has been saved again and then left alone for kSettleTime; nullopt before. Each save
  // is read once.
  std::optional<ConfigReading> poll(Clock::time_point now);

 private:
  using FileTime = std::optional<std::filesystem::file_time_type>;  // nullopt: the file is missing

  [[nodiscard]] FileTime file_time() const;
  [[nodiscard]] bool can_open() const;

  std::filesystem::path file_;
  FileTime read_time_;  // the version of the file the station runs with, or read last
  bool is_changed_ = false;
  FileTime changed_time_;
  Clock::time_point changed_since_;
};

}  // namespace ondos::launcher
