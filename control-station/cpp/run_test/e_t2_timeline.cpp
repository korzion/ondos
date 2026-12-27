#include "run_test/e_t2_timeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "run_test/fixture_lines.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kMazeFile[] = "maze.jsonl";
constexpr char kTelemetryFile[] = "telemetry.json";
constexpr char kStepsFile[] = "steps.json";
constexpr char kCommandAction[] = "command";
constexpr std::array<const char*, 6> kStepActions{"play",  kCommandAction, "set",
                                                  "reset", "stop_stream",  "start_stream"};
// The other cs/command fields that a command step may give (IF-07).
constexpr std::array<const char*, 3> kCommandFields{"mode", "file", "speed"};

struct Stream {
  double rate_hz = 0.0;
  Json start_message;
  Json message;  // what it sends now
  bool is_running = true;
};
using Streams = std::map<std::string, Stream>;

template <typename Names>
bool contains(const Names& names, const std::string& name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

// vision/maze holds the fields of a maze file and two more (IF-04).
MazeGrid maze_from_message(Json message) {
  message.erase("source");
  message.erase("target_cell");
  return MazeGrid::from_json(message);
}

// The stream fields that depend on the maze: the ball lies in the centre of the start cell, and the route is the one
// the shared route function gives for it, so an edited maze needs no other change.
std::map<std::string, Json> maze_fields(const TestContext& t) {
  const std::vector<FixtureLine> lines = read_fixture_lines(t, kMazeFile);
  const Json maze_message = message_on(lines, topics::kVisionMaze, kMazeFile);
  const MazeGrid maze = maze_from_message(maze_message);
  if (!maze.start_cell()) {
    throw std::runtime_error(std::string(kMazeFile) + ": the maze needs a start_cell, the ball is placed there");
  }
  const BoardPoint ball = maze.cell_centre_mm(*maze.start_cell());
  const auto steps = message_on(lines, topics::kPlanDistanceMap, kMazeFile).at("steps").get<DistanceMap>();
  const Route route = plan_route(maze, steps, ball);

  msg::PlanRoute route_message;
  route_message.maze_id = maze.maze_id();
  route_message.status = route.status;
  route_message.ball_cell = route.ball_cell;
  route_message.target_points_mm = route.target_points_mm;
  route_message.distance_to_exit_cells = route.distance_to_exit_cells;
  Json route_fields = message_fields(route_message);
  route_fields["target_cell"] = maze_message.at("target_cell");
  route_fields.erase("ball_seq");  // stays as telemetry.json gives it

  return {{std::string(topics::kVisionBall),
           {{"x_mm", ball.x_mm}, {"y_mm", ball.y_mm}, {"meas_x_mm", ball.x_mm}, {"meas_y_mm", ball.y_mm}}},
          {std::string(topics::kPlanRoute), route_fields},
          {std::string(topics::kVisionEditState), {{"maze_id", maze.maze_id()}}}};
}

Streams load_streams(const TestContext& t) {
  Streams streams;
  const Json telemetry = t.load_json(kTelemetryFile);
  for (const Json& entry : telemetry.at("streams")) {
    const Json& message = entry.at("msg");
    streams[entry.at("topic").get<std::string>()] = {entry.at("rate_hz").get<double>(), message, message};
  }
  for (const auto& [topic, fields] : maze_fields(t)) {
    const auto stream = streams.find(topic);
    if (stream != streams.end()) {
      stream->second.start_message.update(fields);
      stream->second.message = stream->second.start_message;
    }
  }
  return streams;
}

std::string action_of(const Json& step) {
  std::vector<std::string> actions;
  bool has_unknown_key = false;
  for (const auto& item : step.items()) {
    if (contains(kStepActions, item.key())) {
      actions.push_back(item.key());
    } else if (!step.contains(kCommandAction) || !contains(kCommandFields, item.key())) {
      has_unknown_key = true;
    }
  }
  if (actions.size() != 1 || has_unknown_key) {
    std::string known;
    for (const char* action : kStepActions) {
      known += (known.empty() ? "" : ", ") + std::string(action);
    }
    throw std::runtime_error(std::string(kStepsFile) + ": a step has exactly one of " + known + ", got " +
                             step.dump());
  }
  return actions.front();
}

Stream& stream_of(Streams& streams, const std::string& topic, const Json& step) {
  const auto found = streams.find(topic);
  if (found == streams.end()) {
    throw std::runtime_error(std::string(kStepsFile) + ": " + step.dump() + " names " + topic +
                             ", which is not a stream in " + kTelemetryFile);
  }
  return found->second;
}

FixtureLine command_line(const Json& step, std::size_t step_number, double at_s) {
  Json message{{"cmd", step.at(kCommandAction)}, {"request_id", "e-t2-" + std::to_string(step_number)}};
  for (const char* field : kCommandFields) {
    message[field] = step.value(field, Json(nullptr));
  }
  return {at_s, std::string(topics::kCsCommand), message};
}

// Changes the streams that the step names and returns the messages it sends.
std::vector<FixtureLine> apply_step(const TestContext& t, const Json& step, std::size_t step_number, double at_s,
                                    Streams& streams) {
  const std::string action = action_of(step);
  const Json& value = step.at(action);
  if (action == "play") {
    std::vector<FixtureLine> lines = read_fixture_lines(t, value.get<std::string>());
    for (FixtureLine& line : lines) {
      line.t_s += at_s;
    }
    return lines;
  }
  if (action == kCommandAction) {
    return {command_line(step, step_number, at_s)};
  }
  if (action == "set") {
    for (const auto& item : value.items()) {
      stream_of(streams, item.key(), step).message.update(item.value());
    }
    return {};
  }
  Stream& stream = stream_of(streams, value.get<std::string>(), step);
  if (action == "reset") {
    stream.message = stream.start_message;
  } else {
    stream.is_running = action == "start_stream";
  }
  return {};
}

// Message n of a stream is sent at n / rate_hz, so the streams keep their rate from one step to the next.
void add_stream_lines(const Streams& streams, double start_s, double end_s, std::vector<FixtureLine>& lines) {
  for (const auto& [topic, stream] : streams) {
    if (!stream.is_running) {
      continue;
    }
    const auto end = static_cast<int>(std::ceil(end_s * stream.rate_hz));
    for (auto n = static_cast<int>(std::ceil(start_s * stream.rate_hz)); n < end; ++n) {
      lines.push_back({n / stream.rate_hz, topic, stream.message});
    }
  }
}

// ASSUMPTION: the design document gives the app no age limit for plan/route (only GameManager's 300 ms, section 5.3),
// so Resume follows only the status of the last route the app got, also when the route stream stops (rule 9,
// recorded in #89).
bool is_last_route_valid(const Streams& streams) {
  const auto route = streams.find(std::string(topics::kPlanRoute));
  return route != streams.end() && route->second.message.at("status") == Json(msg::to_string(msg::RouteStatus::kValid));
}

}  // namespace

Timeline build_timeline(const TestContext& t, double step_s) {
  const Json steps = t.load_json(kStepsFile).at("steps");
  Streams streams = load_streams(t);
  Timeline timeline;
  for (std::size_t i = 0; i <= steps.size(); ++i) {
    const double start_s = static_cast<double>(i) * step_s;
    const double end_s = static_cast<double>(i + 1) * step_s;
    std::string label = "before the first step";
    if (i > 0) {
      const Json& step = steps.at(i - 1);
      label = "step " + std::to_string(i) + " " + step.dump();
      const std::vector<FixtureLine> sent = apply_step(t, step, i, start_s, streams);
      timeline.lines.insert(timeline.lines.end(), sent.begin(), sent.end());
    }
    add_stream_lines(streams, start_s, end_s, timeline.lines);
    timeline.intervals.push_back({label, end_s, is_last_route_valid(streams)});
  }
  std::stable_sort(timeline.lines.begin(), timeline.lines.end(),
                   [](const FixtureLine& left, const FixtureLine& right) { return left.t_s < right.t_s; });
  return timeline;
}

}  // namespace ondos::control_station::requirement_tests
