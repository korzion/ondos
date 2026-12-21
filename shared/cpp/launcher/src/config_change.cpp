#include "config_change.h"

namespace ondos::launcher {
namespace {

const ProgramSetting* find_setting(const LauncherConfig& config, const std::string& program) {
  for (const auto& setting : config.programs) {
    if (setting.program == program) {
      return &setting;
    }
  }
  return nullptr;
}

bool is_same_setting(const ProgramSetting& left, const ProgramSetting& right) {
  return left.mode == right.mode && left.stub_script == right.stub_script;
}

}  // namespace

ConfigChange config_change(const LauncherConfig& running, const LauncherConfig& saved, const CommandOf& command_of) {
  ConfigChange change{running, {}, {}};
  change.config.serial_port = saved.serial_port;
  change.config.camera_index = saved.camera_index;
  for (const auto& setting : running.programs) {
    if (setting.mode != RunMode::Off && command_of(setting, running) != command_of(setting, change.config)) {
      change.restarted.push_back(setting.program);
    }
  }
  if (saved.cpp_folder != running.cpp_folder) {
    change.next_start.emplace_back("cpp_folder");
  }
  for (const auto& setting : running.programs) {
    const ProgramSetting* saved_setting = find_setting(saved, setting.program);
    if (saved_setting == nullptr || !is_same_setting(setting, *saved_setting)) {
      change.next_start.push_back("programs." + setting.program);
    }
  }
  return change;
}

}  // namespace ondos::launcher
