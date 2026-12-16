// Comparison test of the IF-09 port (CONTRIBUTING, C++ port).
//
// Reading: the old Python code (shared.tools.replay: read_jsonl, load_fixture, validate_file) decided about the same
// inputs; its answers are saved in golden/if09/python_reader_golden.json (see golden/if09/README.md). The C++ reader
// must accept and refuse the same inputs and return the same header, times, topics and order.
//
// Writing: golden/if09/recorder_ts_output.jsonl is a file that the old TypeScript Recorder
// (control-station/recorder.ts) wrote. The C++ writer gets its header and lines and must write the same JSON, with the
// fields in the same order.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/recording.h"
#include "ondos/recording_writer.h"
#include "recording_test_support.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(fs::path(ONDOS_IF09_GOLDEN_DIR) / "python_reader_golden.json", std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

void expect_same_header(const RecordingHeader& header, const Json& python) {
  EXPECT_EQ(header.format_version, python.at("format_version").get<int>());
  EXPECT_EQ(header.game_id, python.at("game_id").get<std::string>());
  EXPECT_EQ(header.maze_id, python.at("maze_id").get<std::string>());
  EXPECT_EQ(header.mode, python.at("mode").get<std::string>());
  EXPECT_DOUBLE_EQ(header.start_time_s, python.at("start_time_s").get<double>());
  if (python.at("git_commit").is_null()) {
    EXPECT_FALSE(header.git_commit.has_value());
  } else {
    EXPECT_EQ(header.git_commit, python.at("git_commit").get<std::string>());
  }
}

// python_lines is a list of [time, topic]. get_time says which field of a line is its time.
template <typename Line, typename GetTime>
void expect_same_sequence(const std::vector<Line>& lines, const Json& python_lines, GetTime get_time) {
  ASSERT_EQ(lines.size(), python_lines.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    EXPECT_DOUBLE_EQ(get_time(lines[i]), python_lines[i][0].get<double>()) << "line " << i;
    EXPECT_EQ(lines[i].topic, python_lines[i][1].get<std::string>()) << "line " << i;
  }
}

double received_time(const RecordingLine& line) { return line.t_recv_s; }
double fixture_time(const FixtureLine& line) { return line.t_s; }

void expect_same_recording(const fs::path& path, const Json& python) {
  if (!python.at("accepted").get<bool>()) {
    EXPECT_THROW(read_recording(path), std::runtime_error);
    return;
  }
  const Recording recording = read_recording(path);
  expect_same_header(recording.header, python.at("header"));
  expect_same_sequence(recording.lines, python.at("lines"), received_time);
}

void expect_same_fixture(const fs::path& path, const Json& python) {
  if (!python.at("accepted").get<bool>()) {
    EXPECT_THROW(read_fixture(path), std::runtime_error);
    return;
  }
  expect_same_sequence(read_fixture(path), python.at("lines"), fixture_time);
}

TEST(RecordingGolden, TheGoldenFileHasTheCasesWeExpect) {
  // A guard against an empty or moved golden file, which would make the tests below pass without checking anything.
  EXPECT_GE(python_golden().at("recording_cases").size(), 30u);
  EXPECT_GE(python_golden().at("fixture_cases").size(), 15u);
  EXPECT_EQ(python_golden().at("recording_files").size(), 4u);
  EXPECT_EQ(python_golden().at("fixture_files").size(), 9u);
}

TEST_F(RecordingFiles, ReadingARecordingGivesTheAnswerOfThePythonCode) {
  for (const auto& test_case : python_golden().at("recording_cases").items()) {
    SCOPED_TRACE(test_case.key());
    expect_same_recording(write_text("case.jsonl", test_case.value().at("text").get<std::string>()), test_case.value());
  }
}

TEST_F(RecordingFiles, ReadingAFixtureGivesTheAnswerOfThePythonCode) {
  for (const auto& test_case : python_golden().at("fixture_cases").items()) {
    SCOPED_TRACE(test_case.key());
    expect_same_fixture(write_text("case.jsonl", test_case.value().at("text").get<std::string>()), test_case.value());
  }
}

TEST(RecordingGolden, TheRecordingsOfTheRepositoryReadTheSameAsInPython) {
  for (const auto& file : python_golden().at("recording_files").items()) {
    SCOPED_TRACE(file.key());
    expect_same_recording(fs::path(ONDOS_REPO_DIR) / file.key(), file.value());
  }
}

TEST(RecordingGolden, TheFixturesOfTheRepositoryReadTheSameAsInPython) {
  for (const auto& file : python_golden().at("fixture_files").items()) {
    SCOPED_TRACE(file.key());
    expect_same_fixture(fs::path(ONDOS_REPO_DIR) / file.key(), file.value());
  }
}

// The names of the fields of an object, in the order they stand in the text.
std::vector<std::string> field_order(const std::string& text) {
  const nlohmann::ordered_json json = nlohmann::ordered_json::parse(text);  // kept alive while its fields are walked
  std::vector<std::string> names;
  for (const auto& field : json.items()) {
    names.push_back(field.key());
  }
  return names;
}

std::vector<std::string> text_lines(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream stream(text);
  for (std::string line; std::getline(stream, line);) {
    lines.push_back(line);
  }
  return lines;
}

TEST_F(RecordingFiles, TheWriterWritesWhatTheTypeScriptRecorderWrote) {
  const fs::path recorder_file = fs::path(ONDOS_IF09_GOLDEN_DIR) / "recorder_ts_output.jsonl";
  const Recording recorded = read_recording(recorder_file);
  ASSERT_GT(recorded.lines.size(), 20u);

  const fs::path written_file = folder_ / "written.jsonl";
  {
    RecordingWriter writer(written_file, recorded.header);
    for (const RecordingLine& line : recorded.lines) {
      writer.write(line);
    }
  }

  const std::vector<Json> recorded_json = read_json_lines(recorder_file);
  const std::vector<Json> written_json = read_json_lines(written_file);
  ASSERT_EQ(written_json.size(), recorded_json.size());
  for (std::size_t i = 0; i < recorded_json.size(); ++i) {
    EXPECT_EQ(written_json[i], recorded_json[i]) << "line " << i + 1;
  }
}

TEST_F(RecordingFiles, TheWriterKeepsTheFieldOrderOfTheTypeScriptRecorder) {
  const fs::path recorder_file = fs::path(ONDOS_IF09_GOLDEN_DIR) / "recorder_ts_output.jsonl";
  const Recording recorded = read_recording(recorder_file);
  const fs::path written_file = folder_ / "written.jsonl";
  {
    RecordingWriter writer(written_file, recorded.header);
    writer.write(recorded.lines.at(0));
  }

  const std::vector<std::string> recorder_lines = text_lines(read_text(recorder_file));
  const std::vector<std::string> written_lines = text_lines(read_text(written_file));
  ASSERT_EQ(written_lines.size(), 2u);
  EXPECT_EQ(field_order(written_lines[0]), field_order(recorder_lines[0]));  // the header
  EXPECT_EQ(field_order(written_lines[1]), field_order(recorder_lines[1]));  // t_recv_s, topic, msg
}

TEST_F(RecordingFiles, TheWriterEndsTheFileWithANewlineAndWritesNoCarriageReturns) {
  // The TypeScript Recorder ends its lines with \n only. The golden file itself is not checked for this: Git may turn
  // its line endings into \r\n on a Windows checkout.
  const Recording recorded = read_recording(fs::path(ONDOS_IF09_GOLDEN_DIR) / "recorder_ts_output.jsonl");
  const fs::path written_file = folder_ / "written.jsonl";
  { RecordingWriter writer(written_file, recorded.header); }
  const std::string written_text = read_text(written_file);
  EXPECT_EQ(written_text.back(), '\n');
  EXPECT_EQ(written_text.find('\r'), std::string::npos);
}

}  // namespace
}  // namespace ondos
