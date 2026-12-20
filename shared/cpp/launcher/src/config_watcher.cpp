#include "config_watcher.h"

#include <fstream>
#include <system_error>
#include <utility>

namespace ondos::launcher {

ConfigWatcher::ConfigWatcher(std::filesystem::path file) : file_(std::move(file)), read_time_(file_time()) {}

std::optional<ConfigReading> ConfigWatcher::poll(Clock::time_point now) {
  const FileTime time = file_time();
  if (time == read_time_) {
    is_changed_ = false;
    return std::nullopt;
  }
  if (!is_changed_ || time != changed_time_) {
    is_changed_ = true;
    changed_time_ = time;
    changed_since_ = now;
    return std::nullopt;
  }
  if (now - changed_since_ < kSettleTime) {
    return std::nullopt;
  }
  if (time && !can_open() && now - changed_since_ < kSettleTime + kLockedTime) {
    return std::nullopt;  // held by another program: tried again at the next poll
  }
  is_changed_ = false;
  read_time_ = time;
  try {
    return ConfigReading{load_config(file_), {}};
  } catch (const ConfigError& error) {
    return ConfigReading{std::nullopt, error.problems()};
  }
}

ConfigWatcher::FileTime ConfigWatcher::file_time() const {
  std::error_code error;
  const std::filesystem::file_time_type time = std::filesystem::last_write_time(file_, error);
  if (error) {
    return std::nullopt;
  }
  return time;
}

bool ConfigWatcher::can_open() const { return std::ifstream(file_).is_open(); }

}  // namespace ondos::launcher
