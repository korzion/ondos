// Comparison test of GameManager: the C++ class gets the inputs the TypeScript GameManager got and has to publish the
// same messages (CONTRIBUTING, "Comparison test"). The TypeScript output is in golden/game_manager.
#include "game_manager/game_manager.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerSecond = 1000.0;
constexpr double kNumberTolerance = 1e-9;  // Math.hypot and std::hypot may differ in the last bit

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/game_manager/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// Parses a golden message with the checks of the Bus, so the golden inputs are valid messages too.
template <typename Message>
Delivered<Message> parse_delivered(const Json& message) {
  CheckLog log;
  std::optional<Envelope> envelope = parse_envelope(message, log);
  std::optional<Message> parsed = parse_message<Message>(message, log);
  if (!envelope || !parsed) {
    throw std::runtime_error("invalid golden message " + message.dump() + ": " + log.rejection);
  }
  Delivered<Message> delivered;
  delivered.envelope = std::move(*envelope);
  delivered.message = std::move(*parsed);
  delivered.t_recv_s = delivered.envelope.timestamp_s;
  return delivered;
}

// Plays the steps of one scenario against a C++ GameManager and returns what it published, as the golden lists it.
class ScenarioRun {
 public:
  ScenarioRun(const Json& golden, const Json& scenario)
      : start_time_s_(golden.at("start_time_s").get<double>()),
        defaults_(golden.at("defaults")),
        game_manager_([this](std::string_view topic, Json fields) { record(topic, std::move(fields)); },
                      [this] { return now_s_; }, previous_state(scenario.at("previous_state"))) {
    for (const Json& step : scenario.at("steps")) {
      play(step);
    }
  }

  [[nodiscard]] const std::vector<Json>& published() const { return published_; }

 private:
  std::optional<msg::GameState> previous_state(const Json& previous) const {
    if (previous.is_null()) {
      return std::nullopt;
    }
    Json message = previous;
    message.update(Json{{"timestamp_s", start_time_s_}, {"seq", 0}, {"version", 1}, {"writer", "game_manager"}});
    return parse_delivered<msg::GameState>(message).message;
  }

  void record(std::string_view topic, Json fields) {
    published_.push_back(Json::array({std::string(topic), std::move(fields)}));
  }

  // The defaults of the input with the step's fields on top, and the envelope of the TypeScript generator.
  Json build_message(const std::string& input, const Json& fields) {
    const Json& defaults = defaults_.at(input);
    Json message = defaults.at("fields");
    message.update(fields);
    message.update(
        Json{{"timestamp_s", now_s_}, {"seq", seq_++}, {"version", 1}, {"writer", defaults.at("writer")}});
    return message;
  }

  void play(const Json& step) {
    now_s_ = start_time_s_ + step.at(0).get<double>() / kMsPerSecond;
    const std::string input = step.at(1).get<std::string>();
    if (input == "tick") {
      game_manager_.tick(now_s_);
    } else if (input == "online") {
      game_manager_.on_online("vision", step.at(2).get<bool>());
    } else {
      send(input, build_message(input, step.at(2)));
    }
  }

  void send(const std::string& input, const Json& message) {
    if (input == "command") {
      game_manager_.on_command(parse_delivered<msg::CsCommand>(message));
    } else if (input == "variables") {
      game_manager_.on_variables(message);
    } else if (input == "maze") {
      game_manager_.on_maze(parse_delivered<msg::VisionMaze>(message));
    } else if (input == "distance_map") {
      game_manager_.on_distance_map(parse_delivered<msg::PlanDistanceMap>(message));
    } else if (input == "route") {
      game_manager_.on_route(parse_delivered<msg::PlanRoute>(message));
    } else if (input == "ball") {
      game_manager_.on_ball(parse_delivered<msg::VisionBall>(message));
    } else if (input == "edit_state") {
      game_manager_.on_edit_state(parse_delivered<msg::VisionEditState>(message));
    } else if (input == "platform") {
      game_manager_.on_platform_state(parse_delivered<msg::PlatformState>(message));
    } else if (input == "glove") {
      game_manager_.on_glove_state(parse_delivered<msg::GloveState>(message));
    } else {
      throw std::runtime_error("unknown input in the golden steps: " + input);
    }
  }

  double start_time_s_;
  const Json& defaults_;
  double now_s_ = 0.0;
  std::int64_t seq_ = 0;
  std::vector<Json> published_;
  GameManager game_manager_;
};

// game_id is local time: the TypeScript run and this test may be in different time zones. Each id is replaced by its
// order of appearance, so the test still checks when a new id comes and when an old one is kept.
class GameIdNames {
 public:
  void rename(Json& message) {
    Json& fields = message.at(1);
    if (!fields.is_object() || !fields.contains("game_id") || fields.at("game_id").is_null()) {
      return;
    }
    const std::string id = fields.at("game_id").get<std::string>();
    const auto known = names_.find(id);
    const std::string name = known != names_.end() ? known->second : "game-" + std::to_string(names_.size() + 1);
    names_.emplace(id, name);
    fields["game_id"] = name;
  }

 private:
  std::map<std::string, std::string> names_;
};

std::vector<Json> with_game_id_names(std::vector<Json> messages, const std::optional<std::string>& restored_id) {
  GameIdNames names;
  if (restored_id) {  // the restored id is the same in both runs: give it the first name
    Json first = Json::array({"", Json{{"game_id", *restored_id}}});
    names.rename(first);
  }
  for (Json& message : messages) {
    names.rename(message);
  }
  return messages;
}

// Since #323 the descriptions of game/variables_spec come from shared/interfaces/variables.json, where each ends with a
// full stop; the TypeScript table had none. Only that full stop is taken off before the comparison.
std::vector<Json> without_final_full_stops(std::vector<Json> messages) {
  const std::string spec_topic = topics::variables_spec("game");
  for (Json& message : messages) {
    if (message.at(0) != spec_topic) {
      continue;
    }
    for (Json& entry : message.at(1).at("variables")) {
      std::string description = entry.at("description").get<std::string>();
      // Every shared description ends with a full stop; a missing one is a change in variables.json (#398 review).
      const bool has_full_stop = !description.empty() && description.back() == '.';
      EXPECT_TRUE(has_full_stop) << "no final full stop: " << description;
      if (has_full_stop) {
        description.pop_back();
      }
      entry["description"] = description;
    }
  }
  return messages;
}

// Equal JSON, with numbers equal within kNumberTolerance.
bool is_near(const Json& actual, const Json& expected) {
  if (actual.is_number() && expected.is_number()) {
    return std::fabs(actual.get<double>() - expected.get<double>()) <= kNumberTolerance;
  }
  if (actual.is_object() && expected.is_object()) {
    if (actual.size() != expected.size()) {
      return false;
    }
    for (const auto& [name, value] : expected.items()) {
      if (!actual.contains(name) || !is_near(actual.at(name), value)) {
        return false;
      }
    }
    return true;
  }
  if (actual.is_array() && expected.is_array()) {
    if (actual.size() != expected.size()) {
      return false;
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
      if (!is_near(actual[i], expected[i])) {
        return false;
      }
    }
    return true;
  }
  return actual == expected;
}

std::optional<std::string> restored_game_id(const Json& scenario) {
  const Json& previous = scenario.at("previous_state");
  if (previous.is_null() || previous.at("game_id").is_null()) {
    return std::nullopt;
  }
  return previous.at("game_id").get<std::string>();
}

TEST(GameManagerComparison, PublishesTheSameMessagesAsTheTypeScriptClass) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("scenarios").empty());
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    const ScenarioRun run(golden, scenario);
    const std::optional<std::string> restored_id = restored_game_id(scenario);
    const std::vector<Json> actual = with_game_id_names(without_final_full_stops(run.published()), restored_id);
    const std::vector<Json> expected =
        with_game_id_names(scenario.at("published").get<std::vector<Json>>(), restored_id);
    ASSERT_EQ(actual.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
      EXPECT_TRUE(is_near(actual[i], expected[i]))
          << "message " << i << "\n  C++:        " << actual[i].dump() << "\n  TypeScript: " << expected[i].dump();
    }
  }
}

}  // namespace
}  // namespace ondos::control_station
