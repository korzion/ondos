// IF-09 recordings (<game_id>.jsonl) and fixture files: the line types and reading. Body: Arif.
#pragma once

#include <filesystem>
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

// Throw std::runtime_error naming the file and line for a line that is not valid JSON or fails its schema.
Recording read_recording(const std::filesystem::path& path);
std::vector<FixtureLine> read_fixture(const std::filesystem::path& path);  // sorted by t_s

}  // namespace ondos
