#include "config_watcher.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

#include "ondos/json.h"
#include "temp_folder.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace ondos::launcher {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

Json config_with_port(const std::string& serial_port) {
  Json programs = Json::object();
  for (const auto program : start_order()) {
    programs[std::string(program)] = {{"mode", "python"}};
  }
  return {{"cpp_folder", "build/test/bin"}, {"serial_port", serial_port}, {"camera_index", 0}, {"programs", programs}};
}

// The tests set the file times themselves, so that a save is seen whatever the file system's time resolution is.
class ConfigWatcherTest : public ::testing::Test {
 protected:
  void SetUp() override {
    file_ = folder_.write("station.json", config_with_port("COM3").dump());
    start_time_ = std::filesystem::last_write_time(file_);
  }

  // Writes the file as an editor would save it, n seconds after the first version.
  void save(const std::string& text, int n) const {
    folder_.write("station.json", text);
    std::filesystem::last_write_time(file_, start_time_ + seconds(n));
  }

  testing::TempFolder folder_;
  std::filesystem::path file_;
  std::filesystem::file_time_type start_time_;
  ConfigWatcher::Clock::time_point now_ = ConfigWatcher::Clock::now();
};

TEST_F(ConfigWatcherTest, ReportsNothingWhileTheFileIsUnchanged) {
  ConfigWatcher watcher(file_);
  EXPECT_FALSE(watcher.poll(now_).has_value());
  EXPECT_FALSE(watcher.poll(now_ + seconds(10)).has_value());
}

TEST_F(ConfigWatcherTest, ReadsASavedFileOnceItHasSettled) {
  ConfigWatcher watcher(file_);
  save(config_with_port("COM4").dump(), 1);
  EXPECT_FALSE(watcher.poll(now_).has_value());
  EXPECT_FALSE(watcher.poll(now_ + ConfigWatcher::kSettleTime - milliseconds(1)).has_value());
  const std::optional<ConfigReading> reading = watcher.poll(now_ + ConfigWatcher::kSettleTime);
  ASSERT_TRUE(reading.has_value());
  ASSERT_TRUE(reading->config.has_value());
  EXPECT_EQ(reading->config->serial_port, "COM4");
  EXPECT_FALSE(watcher.poll(now_ + seconds(10)).has_value()) << "each save is read once";
}

TEST_F(ConfigWatcherTest, WaitsWhileTheFileKeepsChanging) {
  ConfigWatcher watcher(file_);
  save("{", 1);
  EXPECT_FALSE(watcher.poll(now_).has_value());
  save(config_with_port("COM5").dump(), 2);
  EXPECT_FALSE(watcher.poll(now_ + ConfigWatcher::kSettleTime).has_value()) << "saved again: wait once more";
  const std::optional<ConfigReading> reading = watcher.poll(now_ + 2 * ConfigWatcher::kSettleTime);
  ASSERT_TRUE(reading.has_value());
  ASSERT_TRUE(reading->config.has_value());
  EXPECT_EQ(reading->config->serial_port, "COM5");
}

TEST_F(ConfigWatcherTest, ReportsTheProblemsOfABadSaveAndReadsTheNextOne) {
  ConfigWatcher watcher(file_);
  save("{", 1);
  watcher.poll(now_);
  const std::optional<ConfigReading> bad = watcher.poll(now_ + ConfigWatcher::kSettleTime);
  ASSERT_TRUE(bad.has_value());
  EXPECT_FALSE(bad->config.has_value());
  EXPECT_FALSE(bad->problems.empty());

  save(config_with_port("COM6").dump(), 2);
  watcher.poll(now_ + seconds(1));
  const std::optional<ConfigReading> fixed = watcher.poll(now_ + seconds(1) + ConfigWatcher::kSettleTime);
  ASSERT_TRUE(fixed.has_value());
  ASSERT_TRUE(fixed->config.has_value());
  EXPECT_EQ(fixed->config->serial_port, "COM6");
}

TEST_F(ConfigWatcherTest, ReportsADeletedFile) {
  ConfigWatcher watcher(file_);
  std::filesystem::remove(file_);
  watcher.poll(now_);
  const std::optional<ConfigReading> reading = watcher.poll(now_ + ConfigWatcher::kSettleTime);
  ASSERT_TRUE(reading.has_value());
  EXPECT_FALSE(reading->config.has_value());
  EXPECT_FALSE(reading->problems.empty());
}

#ifdef _WIN32
// Holds the file as an editor or a virus scanner may while it saves or scans it: nobody else can open it.
class HeldFile {
 public:
  explicit HeldFile(const std::filesystem::path& file)
      : handle_(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
  ~HeldFile() {
    if (handle_ != INVALID_HANDLE_VALUE) {
      CloseHandle(handle_);
    }
  }
  HeldFile(const HeldFile&) = delete;
  HeldFile& operator=(const HeldFile&) = delete;
  HeldFile(HeldFile&&) = delete;
  HeldFile& operator=(HeldFile&&) = delete;

  [[nodiscard]] bool is_held() const { return handle_ != INVALID_HANDLE_VALUE; }

 private:
  HANDLE handle_;
};

TEST_F(ConfigWatcherTest, TriesAHeldFileAgainAtTheNextPoll) {
  ConfigWatcher watcher(file_);
  save(config_with_port("COM4").dump(), 1);
  watcher.poll(now_);
  {
    const HeldFile held(file_);
    ASSERT_TRUE(held.is_held());
    EXPECT_FALSE(watcher.poll(now_ + ConfigWatcher::kSettleTime).has_value());
  }
  const std::optional<ConfigReading> reading = watcher.poll(now_ + ConfigWatcher::kSettleTime + milliseconds(100));
  ASSERT_TRUE(reading.has_value());
  ASSERT_TRUE(reading->config.has_value());
  EXPECT_EQ(reading->config->serial_port, "COM4");
}

TEST_F(ConfigWatcherTest, ReportsAFileThatStaysHeld) {
  ConfigWatcher watcher(file_);
  save(config_with_port("COM4").dump(), 1);
  watcher.poll(now_);
  const HeldFile held(file_);
  ASSERT_TRUE(held.is_held());
  EXPECT_FALSE(watcher.poll(now_ + ConfigWatcher::kSettleTime).has_value());
  const std::optional<ConfigReading> reading =
      watcher.poll(now_ + ConfigWatcher::kSettleTime + ConfigWatcher::kLockedTime);
  ASSERT_TRUE(reading.has_value());
  EXPECT_FALSE(reading->config.has_value());
  EXPECT_FALSE(reading->problems.empty());
}
#endif

}  // namespace
}  // namespace ondos::launcher
