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

constexpr std::string_view kBrokerName = "broker";
constexpr std::string_view kInterfacesFolder = "shared/interfaces";
// Online only while it plays a recording (shared/tools/replay), not while it waits for cs/command replay, so the
// launcher does not wait for its sys/online/replay at start.
constexpr std::string_view kOnlineWhilePlayingOnly = "replay";

std::string seconds_text(milliseconds duration) {
  return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(duration).count()) + " s";
}

std::string joined(const std::vector<std::string>& texts) {
  std::string text;
  for (const auto& item : texts) {
    text += (text.empty() ? "" : ", ") + item;
  }
  return text;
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
      stop_requested_(std::move(stop_requested)),
      client_(constants::kBrokerTcpPort) {
  for (const auto& setting : config_.programs) {
    if (setting.mode != RunMode::Off) {
      topics_cleared_on_exit_[setting.program] =
          topics_cleared_on_exit(setting.program, paths_.repository / kInterfacesFolder);
    }
  }
}

bool Station::start() {
  if (!start_broker()) {
    return false;
  }
  for (const auto& setting : config_.programs) {
    if (is_stopping()) {
      return !is_broker_lost_;
    }
    if (setting.mode != RunMode::Off) {
      start_program(setting);
    }
  }
  log_start_summary();
  return true;
}

bool Station::run() {
  while (!is_stopping()) {
    tick();
  }
  return !is_broker_lost_;
}

void Station::stop() {
  if (!broker_) {
    return;  // nothing was started
  }
  log_line("stopping the station");
  for (auto running = programs_.rbegin(); running != programs_.rend(); ++running) {
    stop_program(*running);
  }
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
  wait_until([&] { return client_.is_online(running.program) || running.process.exit_code() || is_stopping(); },
             kOnlineTimeout);
  if (client_.is_online(running.program)) {
    log_line(running.program + " is online");
    return;
  }
  if (!running.process.exit_code() && !is_stopping()) {
    log_line(running.program + " sent no " + topics::sys_online(running.program) + " = true within " +
             seconds_text(kOnlineTimeout) + "; starting the next program");
  }
}

// One line that names every program that is not running as it should, so that it is not lost in the start messages.
void Station::log_start_summary() {
  std::vector<std::string> missing;
  for (const auto& setting : config_.programs) {
    if (setting.mode == RunMode::Off) {
      continue;
    }
    const RunningProgram* running = find_running(setting.program);
    if (running == nullptr) {
      missing.push_back(setting.program + " (did not start)");
    } else if (running->is_exit_reported) {
      missing.push_back(setting.program + " (exited)");
    } else if (setting.program != kOnlineWhilePlayingOnly && !client_.is_online(setting.program)) {
      missing.push_back(setting.program + " (not online)");
    }
  }
  const std::string state = missing.empty() ? "station started" : "station started without " + joined(missing);
  log_line(state + "; Ctrl+C stops it");
}

// Done only when nothing of the program runs any more: what it started may outlive it.
void Station::stop_program(RunningProgram& running) {
  running.is_exit_reported = true;
  running.is_clear_pending = false;
  if (running.process.is_running()) {
    running.process.request_stop();
    wait_until([&] { return !running.process.is_running(); }, kStopTimeout);
  }
  if (running.process.is_running()) {
    log_line(running.program + " did not stop within " + seconds_text(kStopTimeout) + ": killing what is left");
    running.process.kill();
    wait_until([&] { return !running.process.is_running(); }, kKillTimeout);
  }
  log_line("stopped " + running.program);
}

void Station::check_broker() {
  if (!broker_ || broker_->is_exit_reported || !broker_->process.exit_code()) {
    return;
  }
  broker_->is_exit_reported = true;
  is_broker_lost_ = true;
  log_line("the broker exited with code " + std::to_string(*broker_->process.exit_code()) + ", see " +
           broker_->log_file.string());
}

// What the program started is killed first, so that nothing of it writes its topics again after they are cleared.
void Station::handle_exit(RunningProgram& running) {
  if (!running.is_exit_reported && running.process.exit_code()) {
    running.is_exit_reported = true;
    log_line(running.program + " exited with code " + std::to_string(*running.process.exit_code()) + ", see " +
             running.log_file.string());
    running.process.kill();
    running.is_clear_pending = !topics_cleared_on_exit_.at(running.program).empty();
    if (running.is_clear_pending && !client_.is_connected()) {
      log_line("not connected to the broker: the retained topics of " + running.program +
               " are cleared once it is");
    }
  }
  if (running.is_clear_pending && !running.process.is_running() && client_.is_connected()) {
    running.is_clear_pending = !clear_topics_after_exit(running.program);
  }
}

// False if the connection was lost on the way: then they are all cleared again once it is back.
bool Station::clear_topics_after_exit(const std::string& program) {
  const std::vector<std::string>& cleared = topics_cleared_on_exit_.at(program);
  std::vector<std::string> failed;
  for (const auto& topic : cleared) {
    if (!client_.clear_retained(topic)) {
      failed.push_back(topic);
    }
  }
  if (failed.empty()) {
    log_line("cleared the retained topics of " + program + ": " + joined(cleared));
    return true;
  }
  if (!client_.is_connected()) {
    log_line("lost the connection to the broker while clearing the retained topics of " + program +
             ": trying again once it is back");
    return false;
  }
  log_line("could not clear the retained topics of " + program + ": " + joined(failed));
  return true;
}

bool Station::is_stopping() const { return stop_requested_() || is_broker_lost_; }

const Station::RunningProgram* Station::find_running(const std::string& program) const {
  for (const auto& running : programs_) {
    if (running.program == program) {
      return &running;
    }
  }
  return nullptr;
}

void Station::tick() {
  client_.pump(kTick);
  check_broker();
  for (auto& running : programs_) {
    handle_exit(running);
  }
}

void Station::wait_until(const std::function<bool()>& is_done, milliseconds timeout) {
  const Clock::time_point deadline = Clock::now() + timeout;
  while (!is_done() && Clock::now() < deadline) {
    tick();
  }
}

}  // namespace ondos::launcher
