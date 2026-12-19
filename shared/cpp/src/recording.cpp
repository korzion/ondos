#include "ondos/recording.h"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>

#include "ondos/generated/messages.h"
#include "ondos/topic_info.h"
#include "recording_format.h"

namespace ondos {
namespace {

// Field names of the recording_header, recording_line and fixture_line schemas (shared/interfaces/schemas).
constexpr char kTypeKey[] = "type";
constexpr char kHeaderType[] = "header";
constexpr char kFormatVersionKey[] = "format_version";
constexpr char kGameIdKey[] = "game_id";
constexpr char kMazeIdKey[] = "maze_id";
constexpr char kModeKey[] = "mode";
constexpr char kStartTimeKey[] = "start_time_s";
constexpr char kGitCommitKey[] = "git_commit";
constexpr char kReceivedTimeKey[] = "t_recv_s";
constexpr char kFixtureTimeKey[] = "t_s";
constexpr char kTopicKey[] = "topic";
constexpr char kMessageKey[] = "msg";

// game_id is YYYYMMDD-HHMMSS (common.schema.json).
constexpr std::size_t kGameIdLength = 15;
constexpr std::size_t kGameIdDashIndex = 8;

// Where a problem was found, for the error text.
struct Location {
  const std::filesystem::path& file;
  std::size_t line_number;
};

[[noreturn]] void fail(const Location& at, const std::string& why) {
  throw std::runtime_error(at.file.u8string() + ":" + std::to_string(at.line_number) + ": " + why);
}

bool is_blank(const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; }

Json parse_json_text(const Location& at, const std::string& text) {
  try {
    return Json::parse(text);
  } catch (const Json::parse_error& error) {
    fail(at, std::string("not valid JSON: ") + error.what());
  }
}

std::ifstream open_file(const std::filesystem::path& file) {
  std::ifstream input(file, std::ios::binary);  // binary: a line ends with \n or \r\n on every system
  if (!input) {
    throw std::runtime_error("cannot open " + file.u8string());
  }
  return input;
}

// The next line that is not blank; no value at the end of the file. line_number is that of the last line read.
std::optional<Json> read_json_line(const std::filesystem::path& file, std::ifstream& input, std::size_t& line_number) {
  std::string text;
  while (std::getline(input, text)) {
    ++line_number;
    if (!is_blank(text)) {
      return parse_json_text({file, line_number}, text);
    }
  }
  return std::nullopt;
}

void expect_object(const Location& at, const Json& json) {
  if (!json.is_object()) {
    fail(at, "not a JSON object");
  }
}

// The schemas have additionalProperties: false.
void reject_other_fields(const Location& at, const Json& object, std::initializer_list<const char*> allowed) {
  for (const auto& field : object.items()) {
    const auto is_allowed = [&field](const char* name) { return field.key() == name; };
    if (std::none_of(allowed.begin(), allowed.end(), is_allowed)) {
      fail(at, "unexpected field \"" + field.key() + "\"");
    }
  }
}

const Json& expect_field(const Location& at, const Json& object, const char* name) {
  const auto field = object.find(name);
  if (field == object.end()) {
    fail(at, std::string("missing field \"") + name + "\"");
  }
  return *field;
}

std::string expect_string(const Location& at, const Json& object, const char* name) {
  const Json& value = expect_field(at, object, name);
  if (!value.is_string()) {
    fail(at, std::string("field \"") + name + "\" is not a string");
  }
  return value.get<std::string>();
}

double expect_number(const Location& at, const Json& object, const char* name) {
  const Json& value = expect_field(at, object, name);
  if (!value.is_number()) {
    fail(at, std::string("field \"") + name + "\" is not a number");
  }
  return value.get<double>();
}

bool is_game_id(const std::string& text) {
  if (text.size() != kGameIdLength) {
    return false;
  }
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (i == kGameIdDashIndex) {
      if (text[i] != '-') {
        return false;
      }
    } else if (text[i] < '0' || text[i] > '9') {
      return false;
    }
  }
  return true;
}

bool is_mode(const std::string& text) {
  msg::Mode mode = msg::Mode::kGlove;
  return msg::from_string(text, mode);
}

RecordingHeader parse_header(const Location& at, const Json& json) {
  const auto type = json.find(kTypeKey);  // end() when json is not an object
  if (type == json.end() || *type != kHeaderType) {
    fail(at, "first line is not a recording header");
  }
  reject_other_fields(at, json, {kTypeKey, kFormatVersionKey, kGameIdKey, kMazeIdKey, kModeKey, kStartTimeKey, kGitCommitKey});

  if (expect_number(at, json, kFormatVersionKey) != kRecordingFormatVersion) {
    fail(at, "unsupported format_version");
  }
  RecordingHeader header;
  header.game_id = expect_string(at, json, kGameIdKey);
  if (!is_game_id(header.game_id)) {
    fail(at, "game_id is not YYYYMMDD-HHMMSS");
  }
  header.maze_id = expect_string(at, json, kMazeIdKey);
  header.mode = expect_string(at, json, kModeKey);
  if (!is_mode(header.mode)) {
    fail(at, "mode is not glove, ai or simple");
  }
  header.start_time_s = expect_number(at, json, kStartTimeKey);

  const Json& git_commit = expect_field(at, json, kGitCommitKey);
  if (git_commit.is_string()) {
    header.git_commit = git_commit.get<std::string>();
  } else if (!git_commit.is_null()) {
    fail(at, "field \"git_commit\" is not a string or null");
  }
  return header;
}

RecordingLine parse_recording_line(const Location& at, const Json& json) {
  expect_object(at, json);
  reject_other_fields(at, json, {kReceivedTimeKey, kTopicKey, kMessageKey});

  RecordingLine line;
  line.t_recv_s = expect_number(at, json, kReceivedTimeKey);
  line.topic = expect_string(at, json, kTopicKey);
  line.message = expect_field(at, json, kMessageKey);
  line.line_number = at.line_number;
  return line;
}

FixtureLine parse_fixture_line(const Location& at, const Json& json) {
  expect_object(at, json);
  reject_other_fields(at, json, {kFixtureTimeKey, kTopicKey, kMessageKey});

  FixtureLine line;
  line.t_s = expect_number(at, json, kFixtureTimeKey);
  if (line.t_s < 0.0) {
    fail(at, "t_s is below 0");
  }
  line.topic = expect_string(at, json, kTopicKey);
  if (find_topic(line.topic) == nullptr) {
    fail(at, "unknown topic \"" + line.topic + "\"");
  }
  line.message = expect_field(at, json, kMessageKey);
  return line;
}

}  // namespace

RecordingReader::RecordingReader(std::filesystem::path path) : path_(std::move(path)), input_(open_file(path_)) {
  const auto json = read_json_line(path_, input_, line_number_);
  if (!json) {
    throw std::runtime_error(path_.u8string() + ": empty recording file");
  }
  header_ = parse_header({path_, line_number_}, *json);
}

const RecordingHeader& RecordingReader::header() const { return header_; }

std::optional<RecordingLine> RecordingReader::next() {
  const auto json = read_json_line(path_, input_, line_number_);
  if (!json) {
    return std::nullopt;
  }
  return parse_recording_line({path_, line_number_}, *json);
}

std::size_t RecordingReader::line_number() const { return line_number_; }

Recording read_recording(const std::filesystem::path& path) {
  RecordingReader reader(path);
  Recording recording;
  recording.header = reader.header();
  while (auto line = reader.next()) {
    recording.lines.push_back(std::move(*line));
  }
  return recording;
}

std::vector<FixtureLine> read_fixture(const std::filesystem::path& path) {
  std::vector<FixtureLine> lines;
  std::ifstream input = open_file(path);
  std::size_t line_number = 0;
  while (const auto json = read_json_line(path, input, line_number)) {
    lines.push_back(parse_fixture_line({path, line_number}, *json));
  }
  // Stable: lines with the same t_s are published in file order.
  std::stable_sort(lines.begin(), lines.end(), [](const FixtureLine& a, const FixtureLine& b) { return a.t_s < b.t_s; });
  return lines;
}

namespace detail {

std::string recording_header_text(const RecordingHeader& header) {
  nlohmann::ordered_json json;  // keeps the order of IF-09
  json[kTypeKey] = kHeaderType;
  json[kFormatVersionKey] = header.format_version;
  json[kGameIdKey] = header.game_id;
  json[kMazeIdKey] = header.maze_id;
  json[kModeKey] = header.mode;
  json[kStartTimeKey] = header.start_time_s;
  if (header.git_commit) {
    json[kGitCommitKey] = *header.git_commit;
  } else {
    json[kGitCommitKey] = nullptr;
  }
  return json.dump();
}

std::string recording_line_text(const RecordingLine& line) {
  nlohmann::ordered_json json;
  json[kReceivedTimeKey] = line.t_recv_s;
  json[kTopicKey] = line.topic;
  json[kMessageKey] = nlohmann::ordered_json(line.message);
  return json.dump();
}

}  // namespace detail
}  // namespace ondos
