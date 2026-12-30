// Golden comparison tests verifying C++ bench tools match glove-controller/tools/line_joiner.py, bench_session.py,
// and capture_serial.py on tests/golden/bench_tools/python_bench_tools_golden.json (#296).
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/bench_session.h"
#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/capture_serial.h"
#include "ondos/glove_controller/line_joiner.h"
#include "ondos/json.h"

namespace ondos::glove_controller {
namespace {

Json read_golden() {
  std::ifstream file(std::filesystem::u8path(ONDOS_BENCH_TOOLS_GOLDEN_FILE));
  if (!file) {
    throw std::runtime_error("cannot read " ONDOS_BENCH_TOOLS_GOLDEN_FILE);
  }
  return Json::parse(file);
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    throw std::runtime_error("cannot read " + path.string());
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string bytes_from_json(const Json& arr) {
  std::string out;
  out.reserve(arr.size());
  for (const Json& byte : arr) {
    out.push_back(static_cast<char>(byte.get<int>()));
  }
  return out;
}

class JsonRecordingBench : public Bench {
 public:
  void ask(std::string_view message) override { calls.push_back({{"kind", "ask"}, {"arg", std::string(message)}}); }
  void note(std::string_view text) override { calls.push_back({{"kind", "note"}, {"arg", std::string(text)}}); }
  void send(std::string_view command) override { calls.push_back({{"kind", "send"}, {"arg", std::string(command)}}); }
  void wait(double seconds) override { calls.push_back({{"kind", "wait"}, {"arg", seconds}}); }

  Json calls = Json::array();
};

class TempDir {
 public:
  explicit TempDir(const std::string& label) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() / ("ondos_bench_cmp_" + label + "_" + std::to_string(stamp));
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

TEST(BenchToolsComparison, LineJoinerMatchesPython) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("line_joiner_cases").empty());
  for (const Json& entry : golden.at("line_joiner_cases")) {
    SCOPED_TRACE(entry.at("name").get<std::string>());
    LineJoiner joiner;
    const Json& pieces = entry.at("pieces");
    const Json& outputs = entry.at("outputs");
    ASSERT_EQ(pieces.size(), outputs.size());
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      const auto actual = joiner.add(pieces[i].get<std::string>());
      if (outputs[i].is_null()) {
        EXPECT_FALSE(actual.has_value());
      } else {
        ASSERT_TRUE(actual.has_value());
        EXPECT_EQ(*actual, outputs[i].get<std::string>());
      }
    }
  }
}

TEST(BenchToolsComparison, DecodeUtf8ReplaceMatchesPython) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("utf8_cases").empty());
  for (const Json& entry : golden.at("utf8_cases")) {
    SCOPED_TRACE(entry.at("name").get<std::string>());
    const std::string raw = bytes_from_json(entry.at("raw_bytes"));
    EXPECT_EQ(decode_utf8_replace(raw), entry.at("decoded").get<std::string>());
  }
}

TEST(BenchToolsComparison, DriversMatchPython) {
  const Json golden = read_golden();
  const Json& drivers = golden.at("drivers");

  JsonRecordingBench b1;
  run_b_t1(b1);
  EXPECT_EQ(b1.calls, drivers.at("B-T1"));

  const std::filesystem::path csv_path =
      std::filesystem::u8path(ONDOS_GLOVE_FIXTURES_DIR) / "B-T2" / "haptic_cases.csv";
  JsonRecordingBench b2;
  run_b_t2(b2, bt2::parse_cases(read_text(csv_path)));
  EXPECT_EQ(b2.calls, drivers.at("B-T2_fixture"));

  JsonRecordingBench b2_long;
  run_b_t2(b2_long, {bt2::HapticCase{1, 100, 3000, true}, bt2::HapticCase{3, 60, 300, false}});
  EXPECT_EQ(b2_long.calls, drivers.at("B-T2_long"));

  JsonRecordingBench b3;
  run_b_t3(b3);
  EXPECT_EQ(b3.calls, drivers.at("B-T3"));

  JsonRecordingBench b4;
  run_b_t4(b4);
  EXPECT_EQ(b4.calls, drivers.at("B-T4"));
}

TEST(BenchToolsComparison, Bt1SplitAndCaptureSerialMatchPython) {
  const Json golden = read_golden();
  TempDir dir("golden");

  const Json& split = golden.at("b_t1_split");
  const std::filesystem::path capture_path = dir.path() / "capture.log";
  {
    std::ofstream out(capture_path, std::ios::binary);
    out << split.at("capture_text").get<std::string>();
  }
  const Bt1LogPaths paths = write_b_t1_logs(capture_path);
  EXPECT_EQ(read_text(paths.glove), split.at("glove_log").get<std::string>());
  EXPECT_EQ(read_text(paths.receiver), split.at("receiver_log").get<std::string>());

  const Json& cap = golden.at("capture_serial");
  const std::filesystem::path serial_out = dir.path() / "serial.log";
  CaptureLogSink sink(serial_out);
  for (const Json& piece : cap.at("pieces_bytes")) {
    sink.on_bytes(bytes_from_json(piece));
  }
  sink.close();
  EXPECT_EQ(sink.line_count(), cap.at("expected_line_count").get<std::size_t>());
  EXPECT_EQ(read_text(serial_out), cap.at("expected_output").get<std::string>());
}

}  // namespace
}  // namespace ondos::glove_controller
