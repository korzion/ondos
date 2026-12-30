// Unit tests for CaptureLogSink and capture_serial CLI option parsing (#296).
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#include "ondos/glove_controller/capture_serial.h"

namespace ondos::glove_controller {
namespace {

class TempDir {
 public:
  explicit TempDir(const std::string& label) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() / ("ondos_capture_test_" + label + "_" + std::to_string(stamp));
    std::filesystem::create_directories(path_);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

std::string read_all(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

TEST(CaptureSerial, JoinsPiecesStripsCrLfAndDropsUnfinishedTail) {
  TempDir dir("sink");
  const std::filesystem::path out = dir.path() / "sub" / "out.log";
  CaptureLogSink sink(out);
  sink.on_bytes("tx,1,100\r\ntx,2,");
  sink.on_bytes("200\n\n");
  sink.on_bytes(std::string("bad,\xff\r\nincomplete"));
  sink.close();

  EXPECT_EQ(sink.line_count(), 4U);
  EXPECT_EQ(read_all(out), std::string("tx,1,100\ntx,2,200\n\nbad,\xEF\xBF\xBD\n"));
}

TEST(CaptureSerial, ParsesCliOptionsAndRejectsBadInputs) {
  const CaptureOptions opt = parse_capture_options({"COM5", "out.log", "--seconds", "12.5", "--baud=921600"});
  EXPECT_FALSE(opt.show_help);
  EXPECT_EQ(opt.port, "COM5");
  EXPECT_EQ(opt.out_file.string(), "out.log");
  EXPECT_DOUBLE_EQ(opt.seconds, 12.5);
  EXPECT_EQ(opt.baud_rate, 921600U);

  const CaptureOptions defaults = parse_capture_options({"/dev/ttyACM0", "cap.log"});
  EXPECT_DOUBLE_EQ(defaults.seconds, kDefaultCaptureSeconds);
  EXPECT_EQ(defaults.baud_rate, kDefaultBaudRate);

  EXPECT_TRUE(parse_capture_options({"--help"}).show_help);
  EXPECT_THROW(parse_capture_options({"COM5"}), std::invalid_argument);
  EXPECT_THROW(parse_capture_options({"COM5", "out.log", "--seconds", "0"}), std::invalid_argument);
  EXPECT_THROW(parse_capture_options({"COM5", "out.log", "--unknown"}), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::glove_controller
