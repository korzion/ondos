#include "run_test/app_session.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"
#include "run_test/button_table.h"
#include "run_test/joined.h"
#include "run_test/ui_log_reader.h"
#include "run_test/wait_until.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr char kUiLogEnvironment[] = "ONDOS_UI_LOG";  // app/main.cpp reads it (test_log.h)
constexpr char kClearingProgram[] = "cs_app";         // the connection that clears topics needs a program id
constexpr std::array<const char*, 5> kProgramsNotAllowed{"cs_app", "game_manager", "bridge", "vision",
                                                         "auto_controller"};

constexpr std::chrono::seconds kBrokerStartLimit{5};
constexpr std::chrono::seconds kAppStartLimit{15};
constexpr std::chrono::seconds kGameManagerStartLimit{5};
constexpr std::chrono::seconds kProgramStopLimit{3};
constexpr std::chrono::seconds kClearLimit{5};
constexpr std::chrono::milliseconds kClearSendTime{200};  // the empty messages leave before the connection closes
constexpr std::chrono::milliseconds kOnlineWait{300};     // the broker delivers the retained sys/online flags
// Programs that waited for a broker connect again within 5 s (the Bus's longest reconnect delay).
constexpr std::chrono::milliseconds kReconnectWait{6000};

const fs::path& output_folder() {
  static const fs::path folder = module_path("out");
  return folder;
}

std::string broker_url(const BusOptions& broker) {
  return "mqtt://" + broker.host + ":" + std::to_string(broker.port);
}

void set_environment(const char* name, const std::string& value) {
#ifdef _WIN32
  const bool is_set = _putenv_s(name, value.c_str()) == 0;
#else
  const bool is_set = setenv(name, value.c_str(), 1) == 0;
#endif
  if (!is_set) {
    throw std::runtime_error(std::string("cannot set ") + name);
  }
}

bool is_broker_running(const TestContext& t) {
  try {
    t.require_broker();
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

void clear_retained(const BusOptions& broker, const std::vector<std::string>& topics) {
  BusOptions options = broker;
  options.announce_online = false;
  EventLoop loop;
  Bus bus(loop, kClearingProgram, options);
  EventLoop::TimerId poll = 0;
  poll = loop.call_every(kWaitPollPeriod, [&] {
    if (!bus.is_connected()) {
      return;
    }
    loop.cancel(poll);
    for (const std::string& topic : topics) {
      bus.clear_retained(topic);
    }
    loop.call_after(kClearSendTime, [&loop] { loop.stop(); });
  });
  loop.call_after(kClearLimit, [] { throw std::runtime_error("cannot clear the retained topics: no broker"); });
  bus.connect();
  loop.run();
  bus.close();
}

// The project's config plus logging: Mosquitto does not log connects and disconnects by itself, and with them a
// dropped connection of the app can be matched with the test's times (from the review of E-T4, #174).
fs::path write_broker_config() {
  const fs::path file = output_folder() / "test-broker.conf";
  std::ifstream project_config(fs::u8path(ONDOS_MOSQUITTO_CONFIG));
  std::ofstream output(file);
  output << project_config.rdbuf() << "\nlog_type notice\nlog_type information\n";
  output.close();
  if (!project_config || !output) {
    throw std::runtime_error("cannot write " + file.u8string());
  }
  return file;
}

}  // namespace

fs::path module_path(const std::string& relative) { return fs::u8path(ONDOS_MODULE_DIR) / fs::u8path(relative); }

std::vector<std::string> retained_game_topics() {
  return {std::string(topics::kGameState), std::string(topics::kVisionMaze), std::string(topics::kPlanDistanceMap)};
}

StationProgram::StationProgram(const fs::path& executable, const BusOptions& broker, const fs::path& log_file)
    : process_({executable, {broker_url(broker)}, fs::u8path(ONDOS_MODULE_DIR)}, log_file) {}

StationProgram::~StationProgram() {
  process_.request_stop();
  wait_until([this] { return !process_.is_running(); }, kProgramStopLimit);
}

bool StationProgram::is_running() { return process_.is_running(); }

AppSession::AppSession(TestContext& t, BusOptions broker, fs::path ui_log, std::vector<std::string> retained_topics)
    : t_(t),
      broker_(std::move(broker)),
      ui_log_(std::move(ui_log)),
      retained_topics_(std::move(retained_topics)) {}

AppSession::~AppSession() {
  if (!app_) {
    return;
  }
  app_.reset();
  if (broker_process_) {
    return;  // it stops now and keeps nothing (shared/bus/mosquitto.conf)
  }
  try {
    clear_retained(broker_, retained_topics_);  // the next app would show this run's game as if it were live
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
  }
}

bool AppSession::start() {
  fs::create_directories(output_folder());
  fs::create_directories(ui_log_.parent_path());
  start_broker_if_needed();
  const std::vector<std::string> running = running_programs();
  if (!t_.check("no other station program is running", running.empty(),
                running.empty() ? "" : "close first: " + joined(running))) {
    return false;
  }
  clear_retained(broker_, retained_topics_);
  start_app();
  return true;
}

bool AppSession::is_app_running() { return app_ && app_->is_running(); }

std::unique_ptr<StationProgram> AppSession::start_game_manager() {
  return std::make_unique<StationProgram>(ONDOS_GAME_MANAGER_EXECUTABLE, broker_,
                                          output_folder() / "test-game-manager-output.txt");
}

void AppSession::start_broker_if_needed() {
  if (is_broker_running(t_)) {
    return;
  }
  const fs::path executable = fs::u8path(ONDOS_MOSQUITTO_EXECUTABLE);
  // The project's config listens on the default address only.
  if (broker_.host != constants::kBrokerHost || broker_.port != constants::kBrokerTcpPort || executable.empty()) {
    throw std::runtime_error("no broker at " + broker_url(broker_) +
                             ", and the test cannot start one there (mosquitto was not found when CMake ran, or this "
                             "is not the station broker's address)");
  }
  const fs::path log_file = output_folder() / "test-broker-output.txt";
  broker_process_ = std::make_unique<launcher::ChildProcess>(
      launcher::Command{executable, {"-c", write_broker_config().u8string()}, fs::u8path(ONDOS_MODULE_DIR)},
      log_file);
  if (!wait_until([this] { return is_broker_running(t_); }, kBrokerStartLimit)) {
    throw std::runtime_error("started mosquitto, but it does not answer at " + broker_url(broker_) +
                             "; its output is in " + log_file.u8string());
  }
  std::cout << "  (started the MQTT broker; it stops again after the test)" << std::endl;
}

std::vector<std::string> AppSession::running_programs() {
  std::vector<std::string> topics;
  for (const char* program : kProgramsNotAllowed) {
    topics.push_back(topics::sys_online(program));
  }
  std::map<std::string, bool> online;
  for (const ObservedMessage& received : t_.observe(topics, broker_process_ ? kReconnectWait : kOnlineWait)) {
    online[received.topic] = received.message == true;
  }
  std::vector<std::string> running;
  for (const char* program : kProgramsNotAllowed) {
    if (online[topics::sys_online(program)]) {
      running.emplace_back(program);
    }
  }
  return running;
}

void AppSession::start_app() {
  fs::remove(ui_log_);  // an old line must not look like the new app connecting
  set_environment(kUiLogEnvironment, ui_log_.string());
  const fs::path log_file = output_folder() / "test-app-output.txt";
  app_ = std::make_unique<StationProgram>(ONDOS_CS_APP_EXECUTABLE, broker_, log_file);
  std::cout << "  (started the app; it closes again after the test)" << std::endl;
  // The app enables E-stop when its bus connects (TopBar).
  const auto is_connected = [this] {
    return enabled_buttons_at(read_ui_log(ui_log_), now_s()) == buttons_without_game_manager();
  };
  const bool is_up = wait_until([&] { return is_connected() || !app_->is_running(); }, kAppStartLimit);
  if (!is_up || !app_->is_running()) {
    throw std::runtime_error("the app did not start and connect to the broker; its output is in " +
                             log_file.u8string());
  }
}

bool check_app_sees_game_manager(TestContext& t, const fs::path& ui_log) {
  const auto has_game_buttons = [&ui_log] {
    const auto shown = enabled_buttons_at(read_ui_log(ui_log), now_s());
    return shown && *shown != buttons_without_game_manager();
  };
  return t.check("the app enables game buttons when GameManager starts",
                 wait_until(has_game_buttons, kGameManagerStartLimit));
}

}  // namespace ondos::control_station::requirement_tests
