#include "station.h"

#include <utility>

#include "launcher_log.h"
#include "ondos/generated/topics.h"
#include "program_command.h"
#include "retained_topics.h"

namespace ondos::launcher {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr milliseconds kTick{100};
constexpr milliseconds kBrokerStartTimeout{5000};
// The Python Auto Controller takes 13-14 s to start (PORTING.md section 15, PyTorch).
constexpr milliseconds kOnlineTimeout{30000};
constexpr milliseconds kStopTimeout{5000};
constexpr milliseconds kKillTimeout{2000};
constexpr milliseconds kClearTimeout{2000};

constexpr std::string_view kBrokerName = "broker";
constexpr std::string_view kInterfacesFolder = "shared/interfaces";
// Online only while it plays a recording (shared/tools/replay), not while it waits for cs/command replay, so the
// launcher does not wait for its sys/online/replay at start.
constexpr std::string_view kOnlineWhilePlayingOnly = "replay";

std::string seconds_text(milliseconds duration) {
  return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(duration).count()) + " s";
}

}  // namespace

Station::RunningProgram::RunningProgram(std::string program_id, std::filesystem::path log_path,
                                        const Command& command)
    : program(std::move(program_id)), log_file(std::move(log_path)), process(command, log_file) {}

Station::Station(LauncherConfig config, StationPaths paths, std::filesystem::path log_folder,
                 StopRequested stop_requested)
    : config_(std::move(config)),
      paths_(std::move(paths)),
      log_folder_(std::move(log_folder)),
      stop_requested_(std::move(stop_requested)) {
  for (const auto& setting : config_.programs) {
    if (setting.mode != RunMode::Off) {
      retained_topics_[setting.program] = retained_topics_of(setting.program, paths_.repository / kInterfacesFolder);
    }
  }
}

bool Station::start() {
  if (!start_broker()) {
    return false;
  }
  for (const auto& setting : config_.programs) {
    if (stop_requested_()) {
      return true;
    }
    if (setting.mode != RunMode::Off) {
      start_program(setting);
    }
  }
  log_line("station started; Ctrl+C stops it");
  return true;
}

void Station::run() {
  while (!stop_requested_()) {
    tick();
  }
}

void Station::stop() {
  if (!broker_) {
    return;  // nothing was started; a broker found on the port is not ours to clear
  }
  log_line("stopping the station");
  for (auto running = programs_.rbegin(); running != programs_.rend(); ++running) {
    stop_program(*running);
  }
  clear_retained_topics();
  stop_program(*broker_);
  log_line("station stopped");
}

bool Station::start_broker() {
  if (client_.try_connect()) {
    log_line("a broker already runs on port " + std::to_string(constants::kBrokerTcpPort) +
             ": stop it, the launcher starts the station broker itself");
    return false;
  }
  broker_.emplace(std::string(kBrokerName), log_folder_ / "broker.log", broker_command(paths_).command);
  wait_until([&] { return client_.is_connected() || broker_->process.exit_code() || stop_requested_(); },
             kBrokerStartTimeout);
  if (!client_.is_connected()) {
    log_line("the broker did not start: see " + broker_->log_file.string());
    return false;
  }
  log_line("broker started, log: " + broker_->log_file.string());
  return true;
}

void Station::start_program(const ProgramSetting& setting) {
  const Command command = program_command(setting, config_, paths_).command;
  const std::filesystem::path log_file = log_folder_ / (setting.program + ".log");
  try {
    programs_.emplace_back(setting.program, log_file, command);
  } catch (const std::exception& error) {
    log_line(setting.program + ": " + error.what());
    return;
  }
  log_line("started " + setting.program + " (" + std::string(mode_name(setting.mode)) + "), log: " +
           log_file.string());
  wait_until_online(programs_.back());
}

void Station::wait_until_online(RunningProgram& running) {
  if (running.program == kOnlineWhilePlayingOnly) {
    return;
  }
  wait_until([&] { return client_.is_online(running.program) || running.process.exit_code() || stop_requested_(); },
             kOnlineTimeout);
  if (client_.is_online(running.program)) {
    log_line(running.program + " is online");
    return;
  }
  if (!running.process.exit_code() && !stop_requested_()) {
    log_line(running.program + " sent no " + topics::sys_online(running.program) + " = true within " +
             seconds_text(kOnlineTimeout) + "; starting the next program");
  }
}

void Station::stop_program(RunningProgram& running) {
  running.is_exit_reported = true;
  if (!running.process.exit_code()) {
    running.process.request_stop();
    wait_until([&] { return running.process.exit_code().has_value(); }, kStopTimeout);
  }
  if (!running.process.exit_code()) {
    log_line(running.program + " did not stop within " + seconds_text(kStopTimeout) + ": killing it");
    running.process.kill();
    wait_until([&] { return running.process.exit_code().has_value(); }, kKillTimeout);
  }
  log_line("stopped " + running.program);
}

void Station::clear_retained_topics() {
  if (!client_.is_connected()) {
    log_line("not connected to the broker: the retained topics are not cleared");
    return;
  }
  for (const auto& [program, topics] : retained_topics_) {
    for (const auto& topic : topics) {
      client_.clear_retained(topic);
    }
  }
  wait_until([&] { return !client_.has_unacknowledged_clears(); }, kClearTimeout);
  if (client_.has_unacknowledged_clears()) {
    log_line("the broker did not confirm every cleared retained topic");
  }
}

void Station::report_exit(RunningProgram& running) {
  const std::optional<int> exit_code = running.process.exit_code();
  if (!exit_code || running.is_exit_reported) {
    return;
  }
  running.is_exit_reported = true;
  log_line(running.program + " exited with code " + std::to_string(*exit_code) + ", see " +
           running.log_file.string());
}

void Station::tick() {
  client_.pump(kTick);
  if (broker_) {
    report_exit(*broker_);
  }
  for (auto& running : programs_) {
    report_exit(running);
  }
}

void Station::wait_until(const std::function<bool()>& is_done, milliseconds timeout) {
  const Clock::time_point deadline = Clock::now() + timeout;
  while (!is_done() && Clock::now() < deadline) {
    tick();
  }
}

}  // namespace ondos::launcher
