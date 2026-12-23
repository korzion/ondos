// Comparison test of VariablesPanel: the C++ panel gets the specs, the person's changes and the modules' answers of the
// real TypeScript VariablesTab at the same times, and has to show, send and log the same (CONTRIBUTING, "Comparison
// test"). The TypeScript output is in golden/variables_panel; its README lists the intended differences.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/variable_row.h"
#include "app/variables_panel.h"
#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kTolerance = 1e-9;
constexpr milliseconds kFramePeriod{50};  // how often the panel is updated, as App does every frame
constexpr char kAppProgram[] = "cs_app";
// "cs/variables/", the pattern without its "+".
constexpr std::string_view kChangeTopicPrefix = topics::kCsVariablesAll.substr(0, topics::kCsVariablesAll.size() - 1);

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/variables_panel/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// The same value; numbers within kTolerance.
bool is_same(const Json& a, const Json& b) {
  if (a.is_number() && b.is_number()) {
    return std::abs(a.get<double>() - b.get<double>()) <= kTolerance;
  }
  if (a.is_structured() && a.type() == b.type() && a.size() == b.size()) {
    auto in_b = b.items().begin();
    for (const auto& [key, value] : a.items()) {
      if (key != in_b.key() || !is_same(value, in_b.value())) {
        return false;
      }
      ++in_b;
    }
    return true;
  }
  return a == b;
}

void expect_same(const Json& actual, const Json& expected) {
  EXPECT_TRUE(is_same(actual, expected)) << "C++:        " << actual << "\nTypeScript: " << expected;
}

// Plays the steps of one scenario, [t_ms, kind, ...], on a fake broker of its own.
class ScenarioPlayer {
 public:
  explicit ScenarioPlayer(const std::filesystem::path& log_path)
      : ui_log_(TestLog(log_path)), sender_(app_bus_), panel_(app_bus_, sender_, ui_log_) {
    app_bus_.connect();
    loop_.call_every(kFramePeriod, [this] {
      sender_.check_timeouts();
      panel_.update();
    });
    run_for(loop_, milliseconds(0));
  }

  void play(const Json& step) {
    const int t_ms = step[0].get<int>();
    run_for(loop_, milliseconds(t_ms - t_ms_));
    t_ms_ = t_ms;
    const std::string kind = step[1];
    if (kind == "spec") {
      publish_spec(step[2], step[3]);
    } else if (kind == "answer") {
      publish_spec(step[2], step[4]);
      reply_done(step[2], step[3]);
    } else if (kind == "set") {
      panel_.apply(step[2], step[3], step[4]);
      changed_names_.push_back(step[3]);
    } else if (kind == "connection") {
      fakes::set_broker_up(step[2].get<bool>());
    } else if (kind != "wait") {
      throw std::invalid_argument("unknown step " + kind);
    }
    run_for(loop_, milliseconds(0));  // delivers the message at this time
    panel_.update();
  }

  // {key: {name: value}}, a choice as its text.
  [[nodiscard]] Json shown() const {
    Json shown = Json::object();
    for (const auto& [key, specs] : specs_) {
      for (const std::string& name : panel_.names(key)) {
        const Json value = panel_.shown_value(key, name).value_or(Json());
        shown[key][name] = is_choice(specs, name) ? Json(choice_text(value)) : value;
      }
    }
    return shown;
  }

  // The cs/variables messages: [topic, fields] without the envelope and the request_id.
  [[nodiscard]] static std::vector<Json> published() {
    std::vector<Json> changes;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic.rfind(kChangeTopicPrefix, 0) != 0) {
        continue;
      }
      Json fields = published.message;
      for (const char* extra : {"timestamp_s", "seq", "version", "writer", "request_id"}) {
        fields.erase(extra);
      }
      changes.push_back(Json::array({published.topic, fields}));
    }
    return changes;
  }

  // The names of the variables the person changed, in order.
  [[nodiscard]] const std::vector<std::string>& changed_names() const { return changed_names_; }

 private:
  static bool is_choice(const Json& specs, const std::string& name) {
    for (const Json& spec : specs) {
      if (spec.at("name") == name) {
        return !spec.at("choices").is_null();
      }
    }
    return false;
  }

  Bus& bus_of(const std::string& program) {
    if (program == kAppProgram) {
      return app_bus_;
    }
    std::unique_ptr<Bus>& bus = module_buses_[program];
    if (!bus) {
      bus = std::make_unique<Bus>(loop_, program);
      bus->connect();
      run_for(loop_, milliseconds(0));
    }
    return *bus;
  }

  void publish_spec(const std::string& key, const Json& variables) {
    specs_[key] = variables;
    bus_of(std::string(config_key_owner(key))).publish(topics::variables_spec(key), Json{{"variables", variables}});
    run_for(loop_, milliseconds(0));
  }

  // The owner's done to the latest change of the variable. The TypeScript app had no replies: there the spec alone was
  // the answer.
  void reply_done(const std::string& key, const std::string& name) {
    msg::SysReply reply;
    reply.result = msg::ReplyResult::kDone;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic == topics::cs_variables(key) && published.message.contains(name)) {
        reply.request_id = published.message.at("request_id").get<std::string>();
      }
    }
    const std::string owner(config_key_owner(key));
    bus_of(owner).publish(topics::sys_reply(owner), message_fields(reply));
  }

  FakeBrokerReset reset_;
  EventLoop loop_;
  Bus app_bus_{loop_, kAppProgram};
  std::map<std::string, std::unique_ptr<Bus>> module_buses_;
  UiLog ui_log_;
  CommandSender sender_;
  VariablesPanel panel_;
  std::map<std::string, Json> specs_;  // the latest spec of every key
  std::vector<std::string> changed_names_;
  int t_ms_ = 0;
};

// The variable lines of a UI log by variable, "key/name", without t_s. TypeScript logged a new row and its value
// together, C++ logs all new rows first: only the order of one variable's lines counts (E-T5 reads them so).
std::map<std::string, Json> lines_by_variable(const std::vector<Json>& lines) {
  std::map<std::string, Json> by_variable;
  for (Json line : lines) {
    line.erase("t_s");
    Json& of_variable = by_variable[line.at("key").get<std::string>() + "/" + line.at("name").get<std::string>()];
    of_variable.push_back(std::move(line));
  }
  return by_variable;
}

void expect_same_log(const std::vector<Json>& actual, const std::vector<Json>& expected) {
  std::map<std::string, Json> actual_lines = lines_by_variable(actual);
  const std::map<std::string, Json> expected_lines = lines_by_variable(expected);
  EXPECT_EQ(actual_lines.size(), expected_lines.size());
  for (const auto& [variable, lines] : expected_lines) {
    SCOPED_TRACE("UI log of " + variable);
    expect_same(actual_lines[variable], lines);
  }
}

// Every change is a message of its own (bus fix 3): of all the values TypeScript sent again, the one that changed.
void expect_same_changes(const std::vector<Json>& actual, const Json& expected,
                         const std::vector<std::string>& changed_names) {
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    const std::string& name = changed_names.at(i);
    expect_same(actual[i], Json::array({expected[i][0], Json{{name, expected[i][1].at(name)}}}));
  }
}

TEST(VariablesPanelComparisonTest, ShowsSendsAndLogsWhatTheTypeScriptTabDid) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("scenarios").empty());
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    const TemporaryFile log_file("ui_log.jsonl");
    ScenarioPlayer player(log_file.path());
    const Json& steps = scenario.at("steps");
    ASSERT_EQ(steps.size(), scenario.at("shown").size());
    for (std::size_t i = 0; i < steps.size(); ++i) {
      SCOPED_TRACE("after step " + steps[i].dump().substr(0, 80));
      player.play(steps[i]);
      expect_same(player.shown(), scenario.at("shown")[i]);
    }
    expect_same_changes(ScenarioPlayer::published(), scenario.at("published"), player.changed_names());
    expect_same_log(log_file.json_lines(), scenario.at("log").get<std::vector<Json>>());
  }
}

TEST(VariablesPanelComparisonTest, ASliderTakesTheValuesTheTypeScriptSliderTook) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("slider_values").empty());
  for (const Json& entry : golden.at("slider_values")) {
    const auto numbers = entry.get<std::vector<double>>();  // min, max, step, position, value
    ASSERT_EQ(numbers.size(), 5U);
    EXPECT_NEAR(snap_to_step(numbers[3], numbers[0], numbers[1], numbers[2]), numbers[4], kTolerance) << entry;
  }
}

}  // namespace
}  // namespace ondos::control_station
