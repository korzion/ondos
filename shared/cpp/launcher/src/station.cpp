#include "station.h"

#include <fstream>
#include <utility>

#include "config_change.h"
#include "launcher_log.h"
#include "ondos/generated/topics.h"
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
// How long a restart waits for the broker connection before it starts the program without clearing its topics.
constexpr milliseconds kReconnectTimeout{5000};
// How long a restart waits for the broker to confirm the clears, so that a late one cannot delete what the new process
// publishes.
constexpr milliseconds kClearConfirmTimeout{2000};

constexpr std::string_view kBrokerName = "broker";
constexpr std::string_view kInterfacesFolder = "shared/interfaces";
// Online only while it plays a recording (shared/tools/replay), not while it waits for cs/command replay, so the
// launcher does not wait for its sys/online/replay at start.
constexpr std::string_view kOnlineWhilePlayingOnly = "replay";
constexpr std::string_view kApp = "cs_app";
constexpr int kClosedExitCode = 0;  // the app's, when its window was closed
// An app that fails sooner than this after its start would fail again at once, so it is not started again.
constexpr milliseconds kMinAppRunTime{3000};
constexpr char kSavedSettings[] = "with the saved settings";
constexpr char kAfterFailure[] = "after it failed";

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

// A line in the program's log between its old and its new output.
void note_restart_in_log(const std::filesystem::path& log_file, const std::string& reason) {
  std::ofstream(log_file, std::ios::app) << "[launcher] restarted " << reason << '\n';
}

}  // namespace

StationSetup station_setup(const StationPaths& paths) {
  return {constants::kBrokerTcpPort, broker_command(paths).command, program_commands(paths),
          paths.repository / kInterfacesFolder};
}

Station::RunningProgram::RunningProgram(std::string program_id, std::filesystem::path log_path)
    : program(std::move(program_id)), log_file(std::move(log_path)) {}

bool Station::RunningProgram::is_running() { return process && process->is_running(); }

Station::Station(LauncherConfig config, StationSetup setup, ConfigWatcher watcher, std::filesystem::path log_folder,
                 StopRequested stop_requested)
    : config_(std::move(config)),
      setup_(std::move(setup)),
      watcher_(std::move(watcher)),
      log_folder_(std::move(log_folder)),
      stop_requested_(std::move(stop_requested)),
      client_(setup_.broker_port) {
  for (const auto& setting : config_.programs) {
    if (setting.mode != RunMode::Off) {
      topics_cleared_on_exit_[setting.program] = topics_cleared_on_exit(setting.program, setup_.interfaces_folder);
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
    restart_failed_app();
    check_config();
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
    log_line("a broker already runs on port " + std::to_string(setup_.broker_port) +
             ": stop it, the launcher starts the station broker itself");
    return false;
  }
  broker_.emplace(std::string(kBrokerName), log_folder_ / "broker.log");
  try {
    broker_->process.emplace(setup_.broker, broker_->log_file);
  } catch (const std::exception& error) {
    log_line("the broker did not start: " + std::string(error.what()));
    return false;
  }
  wait_until([&] { return client_.is_connected() || broker_->process->exit_code() || stop_requested_(); },
             kBrokerStartTimeout);
  if (!client_.is_connected()) {
    log_line("the broker did not start: see " + broker_->log_file.string());
    return false;
  }
  log_line("broker started, log: " + broker_->log_file.string());
  return true;
}

void Station::start_program(const ProgramSetting& setting) {
  RunningProgram& running = programs_.emplace_back(setting.program, log_folder_ / (setting.program + ".log"));
  if (launch(running, setting, LogStart::Empty)) {
    wait_until_online(running);
  }
}

bool Station::launch(RunningProgram& running, const ProgramSetting& setting, LogStart log_start) {
  try {
    running.process.emplace(setup_.program(setting, config_), running.log_file, log_start);
  } catch (const std::exception& error) {
    log_line(running.program + ": " + error.what());
    return false;
  }
  running.started_at = Clock::now();
  running.is_exit_reported = false;
  running.is_clear_pending = false;
  log_line("started " + running.program + " (" + std::string(mode_name(setting.mode)) + "), log: " +
           running.log_file.string());
  return true;
}

void Station::wait_until_online(RunningProgram& running) {
  if (running.program == kOnlineWhilePlayingOnly) {
    return;
  }
  wait_until([&] { return client_.is_online(running.program) || running.process->exit_code() || is_stopping(); },
             kOnlineTimeout);
  if (client_.is_online(running.program)) {
    log_line(running.program + " is online");
    return;
  }
  if (!running.process->exit_code() && !is_stopping()) {
    log_line(running.program + " sent no " + topics::sys_online(running.program) + " = true within " +
             seconds_text(kOnlineTimeout) + "; going on");
  }
}

// One line that names every program that is not running as it should, so that it is not lost in the start messages.
void Station::log_start_summary() {
  std::vector<std::string> missing;
  for (const auto& running : programs_) {
    if (!running.process) {
      missing.push_back(running.program + " (did not start)");
    } else if (running.is_exit_reported) {
      missing.push_back(running.program + " (exited)");
    } else if (running.program != kOnlineWhilePlayingOnly && !client_.is_online(running.program)) {
      missing.push_back(running.program + " (not online)");
    }
  }
  const std::string state = missing.empty() ? "station started" : "station started without " + joined(missing);
  log_line(state + "; Ctrl+C or closing the app stops it");
}

// Done only when nothing of the program runs any more: what it started may outlive it.
void Station::stop_program(RunningProgram& running) {
  if (!running.process) {
    return;  // it never started
  }
  running.is_exit_reported = true;
  running.is_clear_pending = false;
  if (running.process->is_running()) {
    running.process->request_stop();
    wait_until([&] { return !running.process->is_running(); }, kStopTimeout);
  }
  if (running.process->is_running()) {
    log_line(running.program + " did not stop within " + seconds_text(kStopTimeout) + ": killing what is left");
    running.process->kill();
    wait_until([&] { return !running.process->is_running(); }, kKillTimeout);
  }
  log_line("stopped " + running.program);
}

void Station::check_broker() {
  if (!broker_ || !broker_->process || broker_->is_exit_reported || !broker_->process->exit_code()) {
    return;
  }
  broker_->is_exit_reported = true;
  is_broker_lost_ = true;
  log_line("the broker exited with code " + std::to_string(*broker_->process->exit_code()) + ", see " +
           broker_->log_file.string());
}

// What the program started is killed first, so that nothing of it writes its topics again after they are cleared.
void Station::handle_exit(RunningProgram& running) {
  if (!running.process) {
    return;
  }
  if (!running.is_exit_reported && running.process->exit_code()) {
    running.is_exit_reported = true;
    log_line(running.program + " exited with code " + std::to_string(*running.process->exit_code()) + ", see " +
             running.log_file.string());
    if (running.program == kApp) {
      handle_app_exit(running, *running.process->exit_code());
    }
    running.process->kill();
    running.is_clear_pending = !topics_cleared_on_exit_.at(running.program).empty();
    if (running.is_clear_pending && !client_.is_connected()) {
      log_line("not connected to the broker: the retained topics of " + running.program +
               " are cleared once it is");
    }
  }
  if (running.is_clear_pending && !running.process->is_running() && client_.is_connected()) {
    running.is_clear_pending = !clear_topics(running.program);
    if (running.is_clear_pending) {
      log_line("lost the connection to the broker while clearing the retained topics of " + running.program +
               ": trying again once it is back");
    }
  }
}

// Only notes what has to be done: this also runs inside the waits of start() and of a restart. The end of a stub says
// nothing about the operator.
void Station::handle_app_exit(const RunningProgram& app, int exit_code) {
  const ProgramSetting* setting = find_setting(app.program);
  if (setting == nullptr || setting->mode == RunMode::Stub) {
    return;
  }
  if (exit_code == kClosedExitCode) {
    is_app_closed_ = true;
    log_line("the app was closed: the station stops");
  } else if (Clock::now() - app.started_at < kMinAppRunTime) {
    log_line("the app failed within " + seconds_text(kMinAppRunTime) + " of its start: not starting it again");
  } else {
    is_app_restart_pending_ = true;
  }
}

void Station::restart_failed_app() {
  if (!is_app_restart_pending_ || is_stopping()) {
    return;
  }
  is_app_restart_pending_ = false;
  restart_program(std::string(kApp), kAfterFailure);
}

// False if the connection was lost on the way.
bool Station::clear_topics(const std::string& program) {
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
    return false;
  }
  log_line("could not clear the retained topics of " + program + ": " + joined(failed));
  return true;
}

// Only serial_port and camera_index take effect while the station runs; a file with problems changes nothing.
void Station::check_config() {
  const std::optional<ConfigReading> reading = watcher_.poll(Clock::now());
  if (!reading) {
    return;
  }
  const std::string file = watcher_.file().string();
  if (!reading->config) {
    log_line(file + " was saved with problems; the station goes on unchanged:");
    for (const auto& problem : reading->problems) {
      log_line("  - " + problem);
    }
    return;
  }
  const ConfigChange change = config_change(config_, *reading->config, setup_.program);
  for (const auto& key : change.next_start) {
    log_line(file + ": " + key + " takes effect at the next start of the station");
  }
  config_ = change.config;
  if (change.restarted.empty() && change.next_start.empty()) {
    log_line(file + " was saved: no setting changed");
  }
  for (const auto& program : change.restarted) {
    if (is_stopping()) {
      return;
    }
    restart_program(program, kSavedSettings);
  }
}

void Station::restart_program(const std::string& program, const std::string& reason) {
  RunningProgram* running = find_running(program);
  const ProgramSetting* setting = find_setting(program);
  if (running == nullptr || setting == nullptr) {
    return;
  }
  log_line("restarting " + program + " " + reason);
  if (running->is_running()) {
    stop_program(*running);
  }
  running->is_exit_reported = true;
  if (!clear_topics_before_restart(program)) {
    return;  // the station stops
  }
  client_.forget_online(program);
  note_restart_in_log(running->log_file, reason);
  if (launch(*running, *setting, LogStart::Append)) {
    wait_until_online(*running);
  }
}

// With the same exceptions as after an exit (bus fix 4), so that the new process starts from the same state. False if
// the station stops on the way: then the program is not started again.
bool Station::clear_topics_before_restart(const std::string& program) {
  if (topics_cleared_on_exit_.at(program).empty()) {
    return !is_stopping();
  }
  wait_until([&] { return client_.is_connected() || is_stopping(); }, kReconnectTimeout);
  if (is_stopping()) {
    return false;
  }
  if (!client_.is_connected()) {
    log_line("not connected to the broker within " + seconds_text(kReconnectTimeout) + ": " + program +
             " starts again without its retained topics cleared");
    return true;
  }
  if (!clear_topics(program)) {
    log_line("lost the connection to the broker while clearing the retained topics of " + program + ": it starts " +
             "again without them all cleared");
    return !is_stopping();
  }
  wait_until([&] { return !client_.has_unacknowledged_clears() || !client_.is_connected() || is_stopping(); },
             kClearConfirmTimeout);
  if (client_.has_unacknowledged_clears() && !is_stopping()) {
    log_line("the broker has not confirmed every clear of " + program + " within " +
             seconds_text(kClearConfirmTimeout) + "; starting it anyway");
  }
  return !is_stopping();
}

bool Station::is_stopping() const { return stop_requested_() || is_broker_lost_ || is_app_closed_; }

const Station::RunningProgram* Station::find_running(const std::string& program) const {
  for (const auto& running : programs_) {
    if (running.program == program) {
      return &running;
    }
  }
  return nullptr;
}

Station::RunningProgram* Station::find_running(const std::string& program) {
  for (auto& running : programs_) {
    if (running.program == program) {
      return &running;
    }
  }
  return nullptr;
}

const ProgramSetting* Station::find_setting(const std::string& program) const {
  for (const auto& setting : config_.programs) {
    if (setting.program == program) {
      return &setting;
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
