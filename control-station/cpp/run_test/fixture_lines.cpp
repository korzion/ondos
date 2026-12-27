#include "run_test/fixture_lines.h"

#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/topic_info.h"
#include "run_test/joined.h"

namespace ondos::control_station::requirement_tests {

std::vector<FixtureLine> read_fixture_lines(const TestContext& t, const std::string& file) {
  std::vector<FixtureLine> lines;
  for (const Json& line : t.load_jsonl(file)) {
    lines.push_back({line.at("t_s").get<double>(), line.at("topic").get<std::string>(), line.at("msg")});
  }
  return lines;
}

void write_fixture_lines(const std::filesystem::path& file, const std::vector<FixtureLine>& lines) {
  std::ofstream output(file);
  for (const FixtureLine& line : lines) {
    output << Json{{"t_s", line.t_s}, {"topic", line.topic}, {"msg", line.message}}.dump() << '\n';
  }
  output.close();
  if (!output) {
    throw std::runtime_error("cannot write " + file.u8string());
  }
}

Json message_on(const std::vector<FixtureLine>& lines, std::string_view topic, const std::string& file) {
  for (const FixtureLine& line : lines) {
    if (line.topic == topic) {
      return line.message;
    }
  }
  throw std::runtime_error(file + ": no line for " + std::string(topic));
}

std::vector<std::string> message_problems(const std::vector<FixtureLine>& lines) {
  std::set<std::pair<std::string, Json>> seen;
  std::set<std::string> problems;  // one mistake in a stream is repeated in many messages
  for (const FixtureLine& line : lines) {
    if (!seen.emplace(line.topic, line.message).second) {
      continue;
    }
    const TopicInfo* info = find_topic(line.topic);
    Json message{{"timestamp_s", now_s()},
                 {"seq", 0},
                 {"version", info == nullptr ? 1 : info->version},
                 {"writer", info == nullptr ? "" : info->writer}};
    message.update(line.message);
    CheckLog log;
    if (!check_message(line.topic, message, log)) {
      problems.insert(line.topic + ": " + log.rejection);
    }
  }
  return {problems.begin(), problems.end()};
}

bool check_messages(TestContext& t, const std::vector<FixtureLine>& lines) {
  const std::vector<std::string> problems = message_problems(lines);
  return t.check("every fixture message matches its topic schema", problems.empty(), joined(problems, "; "));
}

}  // namespace ondos::control_station::requirement_tests
