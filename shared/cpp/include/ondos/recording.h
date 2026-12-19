// IF-09 recordings (<game_id>.jsonl) and fixture files: the line types and reading. Body: Arif.
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"

namespace ondos {

constexpr int kRecordingFormatVersion = 1;

// Line 1 of a recording.
struct RecordingHeader {
  int format_version = kRecordingFormatVersion;
  std::string game_id;
  std::string maze_id;
  std::string mode;
  double start_time_s = 0.0;
  std::optional<std::string> git_commit;
};

// Every later line: the message exactly as published, envelope included.
struct RecordingLine {
  double t_recv_s = 0.0;
  std::string topic;
  Json message;
  std::size_t line_number = 0;  // in the file it was read from, blank lines counted; 0 = not read from a file
};

struct Recording {
  RecordingHeader header;
  std::vector<RecordingLine> lines;
};

// A line of a fixture file (section 3): the same shape as a recording line, with t_s from the start of the test.
struct FixtureLine {
  double t_s = 0.0;
  std::string topic;
  Json message;  // envelope fields may be left out; the fixture publisher fills them in
};

// Reads a recording line by line, so that a long game can start to play before all of it is read.
class RecordingReader {
 public:
  // Opens the file and reads the header. Throws std::runtime_error if it is not a recording.
  explicit RecordingReader(std::filesystem::path path);

  [[nodiscard]] const RecordingHeader& header() const;

  // The next line; no value at the end of the file. Throws std::runtime_error naming the file and line for a line that
  // is not valid JSON or fails its schema; the next call goes on with the line after it.
  std::optional<RecordingLine> next();

  // The number of the last line read, also when next() threw; the header is line 1.
  [[nodiscard]] std::size_t line_number() const;

 private:
  std::filesystem::path path_;
  std::ifstream input_;
  std::size_t line_number_ = 0;
  RecordingHeader header_;
};

// Throw std::runtime_error naming the file and line for a line that is not valid JSON or fails its schema.
Recording read_recording(const std::filesystem::path& path);
std::vector<FixtureLine> read_fixture(const std::filesystem::path& path);  // sorted by t_s

}  // namespace ondos
