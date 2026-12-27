// The whole station with a broker of its own and stand-in programs (fake_program): what happens when a program
// exits, when the broker exits, and when the configuration file is saved (#401).
#include "station.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "config_watcher.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "other_client.h"
#include "retained_topics.h"
#include "temp_folder.h"
#include "test_broker.h"

namespace ondos::launcher {
namespace {

using std::chrono::milliseconds;
using testing::OtherClient;
using Programs = std::vector<std::string>;

constexpr milliseconds kWaitLimit{20000};
constexpr milliseconds kPollStep{100};
// How long a program that exits by itself runs: long enough for the station to see it online first.
constexpr milliseconds kExitAfter{1500};
constexpr milliseconds kAppExitAfter{4000};  // longer than the launcher asks of an app before it starts it again
constexpr std::string_view kStartedLine = "started with:";  // fake_program's first line
constexpr std::string_view kStopBrokerFile = "stop_broker";  // broker_that_goes_away() goes once it exists
// The settings the station starts with. A stand-in publishes its topics only with these, so that a test sees whether
// a restart has cleared them.
constexpr std::string_view kFirstSerialPort = "COM3";
constexpr int kFirstCameraIndex = 0;

bool eventually(const std::function<bool()>& is_done) {
  const auto deadline = std::chrono::steady_clock::now() + kWaitLimit;
  while (!is_done()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(kPollStep);
  }
  return true;
}

std::string read_file(const std::filesystem::path& file) {
  std::ifstream input(file);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::size_t count_of(const std::string& text, std::string_view part) {
  std::size_t count = 0;
  for (auto found = text.find(part); found != std::string::npos; found = text.find(part, found + part.size())) {
    ++count;
  }
  return count;
}

bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

class StationTest : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!ondos::testing::TestBroker::is_available()) {
      GTEST_SKIP() << "no mosquitto program";
    }
    std::filesystem::create_directories(log_folder_);
  }

  // The station runs on its own thread: it is stopped and waited for even if a check failed.
  void TearDown() override {
    is_stop_requested_ = true;
    if (run_.valid()) {
      run_.wait();
    }
    if (station_) {
      station_->stop();
    }
  }

  // The configuration with these programs in python mode and the others off.
  static Json config(const Programs& running, const std::string& serial_port) {
    Json programs = Json::object();
    for (const auto program : start_order()) {
      const bool is_running = std::find(running.begin(), running.end(), program) != running.end();
      programs[std::string(program)] = {{"mode", is_running ? "python" : "off"}};
    }
    return {{"cpp_folder", "build/test/bin"},
            {"serial_port", serial_port},
            {"camera_index", kFirstCameraIndex},
            {"programs", programs}};
  }

  // Saves the configuration file as an editor would. Its time moves on by a second at each save, so that the watcher
  // sees it whatever the file system's time resolution is.
  void save_config(const std::string& text) {
    folder_.write("station.json", text);
    file_time_ = file_time_ ? *file_time_ + std::chrono::seconds(1) : std::filesystem::last_write_time(config_file_);
    std::filesystem::last_write_time(config_file_, *file_time_);
  }

  [[nodiscard]] Command broker() const {
    return {ONDOS_MOSQUITTO_EXECUTABLE, {"-p", std::to_string(port_)}, folder_.path()};
  }

  // A broker that is killed once stop_broker() is called.
  [[nodiscard]] Command broker_that_goes_away() const {
    return {ONDOS_SPAWNER_EXECUTABLE,
            {"kill-when", (folder_.path() / kStopBrokerFile).string(), ONDOS_MOSQUITTO_EXECUTABLE, "-p",
             std::to_string(port_)},
            folder_.path()};
  }

  void stop_broker() const { folder_.write(std::string(kStopBrokerFile), ""); }

  // A stand-in that publishes the program's retained topics and prints its hardware arguments: the bridge's --port
  // and Vision's --camera, as the real programs get them. A program in orphaning_ is started by a spawner that exits
  // after kExitAfter and leaves the stand-in running, as tsx leaves GameManager.
  [[nodiscard]] Command fake_command(const ProgramSetting& setting, const LauncherConfig& config) const {
    const bool is_exiting = is_in(exiting_, setting.program);
    std::vector<std::string> arguments = {std::to_string(port_), setting.program,
                                          std::to_string(is_exiting ? exit_after_.count() : 0)};
    if (has_first_setting(setting.program, config)) {
      for (const auto& topic : retained_topics_of(setting.program, ONDOS_INTERFACES_DIR)) {
        if (topic != topics::sys_online(setting.program)) {
          arguments.push_back(topic);
        }
      }
    }
    arguments.emplace_back("--");
    if (setting.program == "bridge") {
      arguments.insert(arguments.end(), {"--port", config.serial_port});
    }
    if (setting.program == "vision") {
      arguments.insert(arguments.end(), {"--camera", std::to_string(config.camera_index)});
    }
    if (setting.program == "cs_app" && is_app_closed_by_operator_) {
      arguments.emplace_back("closed");
    }
    if (is_in(orphaning_, setting.program)) {
      arguments.insert(arguments.begin(), {"exit-after", std::to_string(kExitAfter.count()),
                                           ONDOS_FAKE_PROGRAM_EXECUTABLE});
      return {ONDOS_SPAWNER_EXECUTABLE, arguments, folder_.path()};
    }
    return {ONDOS_FAKE_PROGRAM_EXECUTABLE, arguments, folder_.path()};
  }

  // The bridge's and Vision's own setting is the one the station started with; the others have none.
  static bool has_first_setting(const std::string& program, const LauncherConfig& config) {
    if (program == "bridge") {
      return config.serial_port == kFirstSerialPort;
    }
    if (program == "vision") {
      return config.camera_index == kFirstCameraIndex;
    }
    return true;
  }

  static bool is_in(const Programs& programs, const std::string& program) {
    return std::find(programs.begin(), programs.end(), program) != programs.end();
  }

  // Starts the station with these programs, and runs it on its own thread as the launcher's main thread does.
  void start(const Programs& running, Command broker_command) {
    save_config(config(running, std::string(kFirstSerialPort)).dump());
    ConfigWatcher watcher(config_file_);
    StationSetup setup{port_, std::move(broker_command),
                       [this](const ProgramSetting& setting, const LauncherConfig& config) {
                         return fake_command(setting, config);
                       },
                       ONDOS_INTERFACES_DIR};
    station_ = std::make_unique<Station>(load_config(config_file_), std::move(setup), std::move(watcher),
                                         log_folder_, [this] { return is_stop_requested_.load(); });
    ASSERT_TRUE(station_->start());
    run_ = std::async(std::launch::async, [this] { return station_->run(); });
  }

  [[nodiscard]] bool is_running() const { return run_.wait_for(milliseconds(0)) == std::future_status::timeout; }

  [[nodiscard]] std::string log_of(const std::string& program) const {
    return read_file(log_folder_ / (program + ".log"));
  }

  // What a subscriber that comes now gets from the broker.
  [[nodiscard]] bool is_retained(std::string_view topic) const { return retained_payload(topic).has_value(); }

  [[nodiscard]] std::optional<std::string> retained_payload(std::string_view topic) const {
    OtherClient subscriber(port_);
    subscriber.subscribe("#");
    return subscriber.payload_of(topic);
  }

  testing::TempFolder folder_;
  std::filesystem::path config_file_ = folder_.path() / "station.json";
  std::filesystem::path log_folder_ = folder_.path() / "logs";
  std::optional<std::filesystem::file_time_type> file_time_;
  int port_ = ondos::testing::TestBroker().port();
  Programs exiting_;    // the programs that exit by themselves after exit_after_
  milliseconds exit_after_ = kExitAfter;
  bool is_app_closed_by_operator_ = false;  // the app exits with code 0
  Programs orphaning_;  // the programs that exit after kExitAfter and leave what they started running
  std::atomic<bool> is_stop_requested_{false};
  std::unique_ptr<Station> station_;
  std::future<bool> run_;  // after station_, so that it is waited for before the station goes
};

TEST_F(StationTest, ClearsTheRetainedTopicsOfAProgramThatExitsButKeepsTheGameState) {
  exiting_ = {"game_manager"};
  start({"game_manager"}, broker());
  EXPECT_TRUE(eventually([&] { return !is_retained(topics::variables_spec("game")); }));
  EXPECT_TRUE(is_retained(topics::kGameState)) << "GameManager restores from it after a restart";
  EXPECT_TRUE(is_retained(topics::sys_online("game_manager"))) << "its Last Will";
  EXPECT_TRUE(is_running()) << "the station goes on";
}

// #401: "a program exits, what it started is killed, its topics are cleared".
TEST_F(StationTest, KillsWhatAnExitedProgramStartedAndClearsItsTopics) {
  orphaning_ = {"game_manager"};
  start({"game_manager"}, broker());
  ASSERT_EQ(retained_payload(topics::sys_online("game_manager")), "true") << "the stand-in is online";
  EXPECT_TRUE(eventually([&] { return retained_payload(topics::sys_online("game_manager")) == "false"; }))
      << "the stand-in is killed: the broker sends its Last Will";
  EXPECT_TRUE(eventually([&] { return !is_retained(topics::variables_spec("game")); }));
  EXPECT_TRUE(is_retained(topics::kGameState));
  EXPECT_TRUE(is_running());
}

TEST_F(StationTest, StopsWhenTheBrokerExits) {
  start({"bridge"}, broker_that_goes_away());
  EXPECT_TRUE(is_running());
  stop_broker();
  ASSERT_EQ(run_.wait_for(kWaitLimit), std::future_status::ready);
  EXPECT_FALSE(run_.get());
}

TEST_F(StationTest, StopsWhenTheAppIsClosed) {
  exiting_ = {"cs_app"};
  is_app_closed_by_operator_ = true;
  start({"bridge", "cs_app"}, broker());
  ASSERT_EQ(run_.wait_for(kWaitLimit), std::future_status::ready);
  EXPECT_TRUE(run_.get()) << "a clean stop, not an error";
  EXPECT_EQ(count_of(log_of("cs_app"), kStartedLine), 1U);
}

TEST_F(StationTest, StartsAnAppThatFailsAgainAndGoesOn) {
  exiting_ = {"cs_app"};
  exit_after_ = kAppExitAfter;
  start({"bridge", "cs_app"}, broker());
  EXPECT_TRUE(eventually([&] { return count_of(log_of("cs_app"), kStartedLine) == 2U; }));
  EXPECT_TRUE(contains(log_of("cs_app"), "[launcher] restarted after it failed"));
  EXPECT_TRUE(is_running());
  EXPECT_EQ(count_of(log_of("bridge"), kStartedLine), 1U) << "only the app starts again";
}

TEST_F(StationTest, DoesNotStartAnAppAgainThatFailsAtItsStart) {
  exiting_ = {"cs_app"};
  start({"cs_app"}, broker());
  ASSERT_TRUE(eventually([&] { return retained_payload(topics::sys_online("cs_app")) == "false"; }));
  std::this_thread::sleep_for(kExitAfter);
  EXPECT_EQ(count_of(log_of("cs_app"), kStartedLine), 1U);
  EXPECT_TRUE(is_running()) << "the station goes on without it";
}

TEST_F(StationTest, ASavedSerialPortRestartsOnlyTheBridge) {
  start({"bridge", "vision"}, broker());
  ASSERT_TRUE(contains(log_of("bridge"), "--port COM3"));
  ASSERT_TRUE(is_retained(topics::variables_spec("platform")));
  save_config(config({"bridge", "vision"}, "COM4").dump());
  ASSERT_TRUE(eventually([&] { return contains(log_of("bridge"), "--port COM4"); }));
  EXPECT_FALSE(is_retained(topics::variables_spec("platform")))
      << "cleared before the new bridge started, which does not publish it";
  EXPECT_TRUE(eventually([&] { return retained_payload(topics::sys_online("bridge")) == "true"; }));
  EXPECT_TRUE(is_retained(topics::kVisionMaze)) << "Vision is not restarted";
  const std::string bridge_log = log_of("bridge");
  EXPECT_TRUE(contains(bridge_log, "--port COM3")) << "the old output is kept";
  EXPECT_TRUE(contains(bridge_log, "[launcher] restarted"));
  EXPECT_EQ(count_of(log_of("vision"), kStartedLine), 1U);
}

TEST_F(StationTest, ABadSaveKeepsTheStationAsItIsUntilAGoodOne) {
  start({"bridge"}, broker());
  save_config("{");
  std::this_thread::sleep_for(3 * ConfigWatcher::kSettleTime);
  EXPECT_EQ(count_of(log_of("bridge"), kStartedLine), 1U);
  EXPECT_TRUE(is_running());
  save_config(config({"bridge"}, "COM4").dump());
  EXPECT_TRUE(eventually([&] { return contains(log_of("bridge"), "--port COM4"); }));
}

// The usual case: the bridge exits because the port is wrong, and the port is corrected in the file.
TEST_F(StationTest, ABridgeThatHasExitedStartsAgainWithTheSavedPort) {
  exiting_ = {"bridge"};
  start({"bridge"}, broker());
  ASSERT_TRUE(eventually([&] { return !is_retained(topics::variables_spec("platform")); }));
  save_config(config({"bridge"}, "COM4").dump());
  EXPECT_TRUE(eventually([&] { return contains(log_of("bridge"), "--port COM4"); }));
}

}  // namespace
}  // namespace ondos::launcher
