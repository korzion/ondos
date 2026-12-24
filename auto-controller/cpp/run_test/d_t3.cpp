#include "run_test/d_t3.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/auto_controller/bus_wiring.h"
#include "ondos/board_point.h"
#include "ondos/bus.h"
#include "ondos/cell.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"

namespace ondos::auto_controller::test_runner {
namespace {

constexpr double kDT3AnswerTimeoutS = 0.5;
constexpr double kDT3GameRefreshS = 0.1;
constexpr double kDT3SettleS = 0.3;
constexpr double kDT3FramePeriodS = 1.0 / 30.0;
constexpr double kDT3MeasNoiseMm = 0.5;
constexpr double kDT3FrameAgeMs = 15.0;
constexpr double kDT3Percentile = 0.99;
constexpr double kMsPerS = 1000.0;
constexpr const char* kDT3GameId = "20261204-140500";

struct DT3Samples {
  std::vector<double> latencies_ms;
  int unanswered = 0;
  int wrong_topic = 0;
};

struct DT3Params {
  std::string maze_file;
  std::vector<std::string> modes;
  std::optional<std::string> model_version;
  double max_tilt_deg = 0.0;
  double ball_speed_mm_s = 0.0;
  std::uint64_t seed = 0;
  int warmup_samples = 0;
  int samples_per_mode = 0;
  double p99_limit_ms = 0.0;
};

DT3Params parse_d_t3_params(const Json& json) {
  DT3Params p;
  p.maze_file = json.at("maze_file").get<std::string>();
  p.modes = json.at("modes").get<std::vector<std::string>>();
  if (json.contains("model_version") && json["model_version"].is_string()) {
    p.model_version = json["model_version"].get<std::string>();
  }
  p.max_tilt_deg = json.at("max_tilt_deg").get<double>();
  p.ball_speed_mm_s = json.at("ball_speed_mm_s").get<double>();
  p.seed = json.at("seed").get<std::uint64_t>();
  p.warmup_samples = json.at("warmup_samples").get<int>();
  p.samples_per_mode = json.at("samples_per_mode").get<int>();
  p.p99_limit_ms = json.at("p99_limit_ms").get<double>();
  return p;
}

std::string format_fixed(double value, int precision) {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(precision) << value;
  return oss.str();
}

std::string command_topic_for_mode(std::string_view mode) {
  if (mode == "ai") {
    return std::string(topics::kAiTargetTilt);
  }
  if (mode == "simple") {
    return std::string(topics::kControlTargetTilt);
  }
  return {};
}

msg::Mode mode_enum_for_name(std::string_view mode) {
  return mode == "ai" ? msg::Mode::kAi : msg::Mode::kSimple;
}

Cell d_t3_start_cell(const MazeGrid& maze) { return maze.start_cell().value_or(Cell{0, 0}); }

std::vector<Cell> d_t3_shortest_cells(const MazeGrid& maze, const DistanceMap& steps) {
  struct Step {
    std::uint8_t wall_flag;
    int dr;
    int dc;
  };
  constexpr std::array<Step, 4> kSteps = {{
      {kWallNorth, 1, 0},
      {kWallEast, 0, 1},
      {kWallSouth, -1, 0},
      {kWallWest, 0, -1},
  }};
  std::vector<Cell> cells{d_t3_start_cell(maze)};
  while (!(cells.back() == maze.exit_cell())) {
    const Cell cur = cells.back();
    const int cur_dist = steps[static_cast<std::size_t>(cur.row)][static_cast<std::size_t>(cur.col)];
    bool advanced = false;
    for (const Step& step : kSteps) {
      if ((maze.walls(cur) & step.wall_flag) != 0) {
        continue;
      }
      const int nr = cur.row + step.dr;
      const int nc = cur.col + step.dc;
      if (nr < 0 || nr >= maze.rows() || nc < 0 || nc >= maze.cols()) {
        continue;
      }
      if (steps[static_cast<std::size_t>(nr)][static_cast<std::size_t>(nc)] == cur_dist - 1) {
        cells.push_back(Cell{nr, nc});
        advanced = true;
        break;
      }
    }
    if (!advanced) {
      throw std::runtime_error("maze shortest path stalled before exit");
    }
  }
  return cells;
}

class DT3BallPath {
 public:
  DT3BallPath(const MazeGrid& maze, const DistanceMap& steps, double speed_mm_s, std::uint64_t seed)
      : speed_mm_s_(speed_mm_s),
        step_mm_(speed_mm_s * kDT3FramePeriodS),
        // Draws different Gaussian draws than Python's random.gauss for the same seed; harmless for latency timing.
        rng_(static_cast<std::mt19937_64::result_type>(seed)),
        noise_(0.0, kDT3MeasNoiseMm) {
    const std::vector<Cell> cells = d_t3_shortest_cells(maze, steps);
    centres_.reserve(cells.size());
    for (const Cell& cell : cells) {
      centres_.push_back(maze.cell_centre_mm(cell));
    }
  }

  msg::VisionBall next() {
    while (true) {
      if (segment_index_ + 1 >= centres_.size()) {
        segment_index_ = 0;
        along_mm_ = 0.0;
      }
      const BoardPoint& p0 = centres_[segment_index_];
      const BoardPoint& p1 = centres_[segment_index_ + 1];
      const double dx = p1.x_mm - p0.x_mm;
      const double dy = p1.y_mm - p0.y_mm;
      const double length_mm = std::hypot(dx, dy);
      if (along_mm_ < length_mm && length_mm > 0.0) {
        const double ratio = along_mm_ / length_mm;
        msg::VisionBall ball;
        ball.x_mm = p0.x_mm + dx * ratio;
        ball.y_mm = p0.y_mm + dy * ratio;
        ball.vx_mm_s = speed_mm_s_ * dx / length_mm;
        ball.vy_mm_s = speed_mm_s_ * dy / length_mm;
        ball.is_visible = true;
        ball.is_predicted = false;
        ball.is_on_exit = false;
        ball.frame_age_ms = kDT3FrameAgeMs;
        ball.meas_x_mm = ball.x_mm + noise_(rng_);
        ball.meas_y_mm = ball.y_mm + noise_(rng_);
        along_mm_ += step_mm_;
        return ball;
      }
      ++segment_index_;
      along_mm_ = 0.0;
    }
  }

 private:
  double speed_mm_s_;
  double step_mm_;
  std::vector<BoardPoint> centres_;
  std::size_t segment_index_ = 0;
  double along_mm_ = 0.0;
  std::mt19937_64 rng_;
  std::normal_distribution<double> noise_;
};

msg::VisionMaze d_t3_vision_maze(const MazeGrid& maze) {
  msg::VisionMaze out;
  out.maze_id = maze.maze_id();
  out.source = msg::MazeSource::kFileChecked;
  out.cell_size_mm = maze.cell_size_mm();
  out.rows = maze.rows();
  out.cols = maze.cols();
  out.origin_x_mm = maze.origin_mm().x_mm;
  out.origin_y_mm = maze.origin_mm().y_mm;
  out.walls.resize(static_cast<std::size_t>(maze.rows()));
  for (int r = 0; r < maze.rows(); ++r) {
    out.walls[static_cast<std::size_t>(r)].resize(static_cast<std::size_t>(maze.cols()));
    for (int c = 0; c < maze.cols(); ++c) {
      out.walls[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] =
          maze.walls(Cell{r, c});
    }
  }
  out.wall_thickness_mm = maze.wall_thickness_mm();
  out.wall_height_mm = maze.wall_height_mm();
  out.start_cell = maze.start_cell();
  out.exit_cell = maze.exit_cell();
  out.exit_x_mm = maze.exit_mm().x_mm;
  out.exit_y_mm = maze.exit_mm().y_mm;
  out.exit_radius_mm = maze.exit_radius_mm();
  out.target_cell = std::nullopt;
  out.ball_diameter_mm = maze.ball_diameter_mm();
  return out;
}

void publish_d_t3_game_state(Bus& game_bus, const std::string& maze_id, msg::Mode mode) {
  msg::GameState msg;
  msg.state = msg::State::kPlaying;
  msg.mode = mode;
  msg.game_id = std::string(kDT3GameId);
  msg.maze_id = maze_id;
  msg.elapsed_s = 0.0;
  msg.progress_pct = 0.0;
  msg.result = msg::Result::kNone;
  game_bus.publish(std::string(topics::kGameState), message_fields(msg));
}

void publish_d_t3_platform_state(Bus& bridge_bus, msg::Mode mode) {
  msg::PlatformState msg;
  msg.source = mode == msg::Mode::kAi ? msg::PlatformSource::kAi : msg::PlatformSource::kSimple;
  msg.mode = mode;
  msg.is_e_stop = false;
  msg.is_laptop_connected = true;
  msg.is_glove_connected = false;
  msg.fault = msg::Fault::kNone;
  bridge_bus.publish(std::string(topics::kPlatformState), message_fields(msg));
}

void publish_d_t3_setup(Bus& vision_bus, Bus& game_bus, Bus& bridge_bus, const MazeGrid& maze,
                        const DistanceMap& steps, msg::Mode mode, double max_tilt_deg) {
  vision_bus.publish(std::string(topics::kVisionMaze), message_fields(d_t3_vision_maze(maze)));

  msg::PlanDistanceMap dmap;
  dmap.maze_id = maze.maze_id();
  dmap.rows = maze.rows();
  dmap.cols = maze.cols();
  dmap.target_cell = std::nullopt;
  dmap.steps = steps;
  vision_bus.publish(std::string(topics::kPlanDistanceMap), message_fields(dmap));

  msg::VariableSpecEntry var;
  var.name = "max_tilt_deg";
  var.value = max_tilt_deg;
  var.default_value = max_tilt_deg;
  var.min = 0.0;
  var.max = 15.0;
  var.step = 0.5;
  var.is_live = true;
  var.description = "Maximum allowed platform tilt angle.";
  msg::VariablesSpec spec;
  spec.variables.push_back(std::move(var));
  bridge_bus.publish(topics::variables_spec("platform"), message_fields(spec));

  publish_d_t3_game_state(game_bus, maze.maze_id(), mode);
  publish_d_t3_platform_state(bridge_bus, mode);
}

constexpr std::chrono::milliseconds kConnectTimeout{5000};
constexpr std::chrono::milliseconds kClearConnectTimeout{3000};
constexpr std::chrono::milliseconds kPollPeriod{5};

bool run_until(EventLoop& loop, const std::function<bool()>& done,
               std::chrono::milliseconds limit) {
  if (done()) {
    return true;
  }
  bool is_done = false;
  const auto poll = loop.call_every(kPollPeriod, [&] {
    if (done()) {
      is_done = true;
      loop.stop();
    }
  });
  const auto timeout = loop.call_after(limit, [&] { loop.stop(); });
  loop.run();
  loop.cancel(poll);
  loop.cancel(timeout);
  return is_done;
}

// Wait until the broker has processed every earlier packet on this connection (as bus_test.cpp).
void settle(EventLoop& loop, Bus& bus, const std::string& program) {
  bool is_seen = false;
  const auto id = bus.subscribe(topics::sys_online(program),
                                [&](const ReceivedMessage&) { is_seen = true; });
  run_until(loop, [&] { return is_seen; }, kClearConnectTimeout);
  bus.unsubscribe(id);
}

void clear_d_t3_retained(const std::string& host, int port) {
  EventLoop loop;
  BusOptions opts;
  opts.host = host;
  opts.port = port;
  Bus bus(loop, "auto_controller", opts);
  bus.connect();
  if (!run_until(loop, [&] { return bus.is_connected(); }, kClearConnectTimeout)) {
    bus.close();
    return;
  }
  const std::vector<std::string> retained = {
      std::string(topics::kGameState),
      std::string(topics::kVisionMaze),
      std::string(topics::kPlanDistanceMap),
      topics::variables_spec("platform"),
      topics::variables_spec("ai"),
      topics::variables_spec("pid"),
      topics::cs_variables("ai"),
      topics::cs_variables("pid"),
      topics::sys_online("vision"),
  };
  for (const std::string& topic : retained) {
    bus.clear_retained(topic);
  }
  // Keep sys/online/auto_controller until settle() reads our own retained entry; bus.close() sets it to false.
  settle(loop, bus, "auto_controller");
  bus.close();
}

DT3Samples run_d_t3_mode(const std::string& host, int port, const std::string& mode,
                         const MazeGrid& maze, const DistanceMap& steps, const DT3Params& params,
                         const std::optional<AIController>& ai_controller) {
  EventLoop loop;
  BusOptions bus_opts;
  bus_opts.host = host;
  bus_opts.port = port;

  Bus app_bus(loop, "auto_controller", bus_opts);
  Bus vision_bus(loop, "vision", bus_opts);
  Bus game_bus(loop, "game_manager", bus_opts);
  Bus bridge_bus(loop, "bridge", bus_opts);

  std::map<std::int64_t, std::vector<double>> arrivals_s;
  std::map<std::int64_t, std::pair<std::string, double>> commands;
  std::optional<std::int64_t> awaited_seq;
  bool answered_current = false;
  EventLoop::TimerId timeout_timer = 0;

  AutoControllerApp::Options app_options;
  app_options.models_dir = ONDOS_MODELS_DIR;
  app_options.load_default_model = false;
  app_options.initial_ai_controller = ai_controller;

  std::function<void()> send_next_sample;
  AutoControllerApp app(
      [&](std::string_view topic, const Json& fields) {
        const std::string topic_str(topic);
        app_bus.publish(topic_str, fields);
        if (topic == topics::kAiTargetTilt || topic == topics::kControlTargetTilt) {
          const double published_s = now_s();
          const std::int64_t ball_seq = fields.at("ball_seq").get<std::int64_t>();
          commands[ball_seq] = {topic_str, published_s};
          if (awaited_seq.has_value() && *awaited_seq == ball_seq) {
            answered_current = true;
            awaited_seq.reset();
            if (timeout_timer != 0) {
              loop.cancel(timeout_timer);
              timeout_timer = 0;
            }
            loop.post(send_next_sample);
          }
        }
      },
      []() { return now_s(); },
      std::move(app_options));

  // Register timing probes before subscribe_inputs so arrival timestamps precede app processing.
  app_bus.subscribe(std::string(topics::kVisionBall),
                    [&](const ReceivedMessage& received) {
                      const std::int64_t seq = received.message.at("seq").get<std::int64_t>();
                      arrivals_s[seq].push_back(received.t_recv_s);
                    },
                    ReplayMessages::Ignore);
  app_bus.subscribe(std::string(topics::kPlanRoute),
                    [&](const ReceivedMessage& received) {
                      const std::int64_t ball_seq =
                          received.message.at("ball_seq").get<std::int64_t>();
                      arrivals_s[ball_seq].push_back(received.t_recv_s);
                    },
                    ReplayMessages::Ignore);
  subscribe_inputs(app_bus, app);

  app_bus.connect();
  vision_bus.connect();
  game_bus.connect();
  bridge_bus.connect();

  const bool all_connected = run_until(
      loop,
      [&] {
        return app_bus.is_connected() && vision_bus.is_connected() && game_bus.is_connected() &&
               bridge_bus.is_connected();
      },
      kConnectTimeout);
  if (!all_connected) {
    bridge_bus.close();
    game_bus.close();
    vision_bus.close();
    app_bus.close();
    throw std::runtime_error("timed out waiting for D-T3 MQTT buses to connect");
  }

  const msg::Mode mode_enum = mode_enum_for_name(mode);
  app.start();
  publish_d_t3_setup(vision_bus, game_bus, bridge_bus, maze, steps, mode_enum, params.max_tilt_deg);

  DT3BallPath path(maze, steps, params.ball_speed_mm_s, params.seed);
  const int total_samples = params.warmup_samples + params.samples_per_mode;
  int next_index = 0;
  double last_game_s = now_s();

  send_next_sample = [&]() {
    if (next_index >= total_samples) {
      loop.stop();
      return;
    }
    const int sample_index = next_index++;
    publish_d_t3_platform_state(bridge_bus, mode_enum);
    const double t_now = now_s();
    if (t_now - last_game_s >= kDT3GameRefreshS) {
      publish_d_t3_game_state(game_bus, maze.maze_id(), mode_enum);
      last_game_s = now_s();
    }

    const msg::VisionBall ball = path.next();
    const Route route = plan_route(maze, steps, BoardPoint{ball.x_mm, ball.y_mm});
    const auto ball_seq = static_cast<std::int64_t>(sample_index);

    msg::PlanRoute route_msg;
    route_msg.maze_id = maze.maze_id();
    route_msg.target_cell = std::nullopt;
    route_msg.ball_seq = ball_seq;
    route_msg.status = route.status;
    route_msg.ball_cell = route.ball_cell;
    route_msg.target_points_mm = route.target_points_mm;
    route_msg.distance_to_exit_cells = route.distance_to_exit_cells;

    awaited_seq = ball_seq;
    answered_current = false;
    timeout_timer = loop.call_after(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::duration<double>(kDT3AnswerTimeoutS)),
        [&, expected = ball_seq]() {
          if (awaited_seq.has_value() && *awaited_seq == expected && !answered_current) {
            awaited_seq.reset();
            send_next_sample();
          }
        });

    const bool route_first = (sample_index % 2) == 1;
    if (route_first) {
      vision_bus.publish(std::string(topics::kPlanRoute), message_fields(route_msg));
    }
    vision_bus.publish(std::string(topics::kVisionBall), message_fields(ball));
    if (!route_first) {
      vision_bus.publish(std::string(topics::kPlanRoute), message_fields(route_msg));
    }
  };

  loop.call_after(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::duration<double>(kDT3SettleS)),
      send_next_sample);
  loop.call_every(AutoControllerApp::kStatusPeriod, [&app]() { app.tick(); });

  loop.run();

  bridge_bus.close();
  game_bus.close();
  vision_bus.close();
  app_bus.close();

  DT3Samples samples;
  const std::string expected_topic = command_topic_for_mode(mode);
  for (int i = params.warmup_samples; i < total_samples; ++i) {
    const auto seq = static_cast<std::int64_t>(i);
    const auto cmd_it = commands.find(seq);
    const auto arr_it = arrivals_s.find(seq);
    if (cmd_it == commands.end() || arr_it == arrivals_s.end() || arr_it->second.size() != 2) {
      ++samples.unanswered;
    } else if (cmd_it->second.first != expected_topic) {
      ++samples.wrong_topic;
    } else {
      const double last_arrival_s = std::max(arr_it->second[0], arr_it->second[1]);
      samples.latencies_ms.push_back((cmd_it->second.second - last_arrival_s) * kMsPerS);
    }
  }
  return samples;
}

double nearest_rank(std::vector<double> values, double fraction) {
  std::sort(values.begin(), values.end());
  const std::size_t raw_rank =
      static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(values.size())));
  const std::size_t idx = raw_rank > 0 ? raw_rank - 1 : 0;
  return values.at(idx);
}

void check_d_t3_mode(TestContext& t, const std::string& mode, double limit_ms,
                     const DT3Samples& samples, const std::string& model_note) {
  const std::string topic = command_topic_for_mode(mode);
  t.check(mode + ": every command on " + topic, samples.wrong_topic == 0,
          std::to_string(samples.wrong_topic) + " on the other mode's topic");

  std::vector<double> times_ms = samples.latencies_ms;
  for (int i = 0; i < samples.unanswered; ++i) {
    times_ms.push_back(std::numeric_limits<double>::infinity());
  }
  const double p99_ms = nearest_rank(times_ms, kDT3Percentile);
  const double median_ms = nearest_rank(times_ms, 0.5);
  const std::string largest =
      samples.latencies_ms.empty()
          ? "none"
          : format_fixed(*std::max_element(samples.latencies_ms.begin(), samples.latencies_ms.end()),
                         2) +
                " ms";
  const std::string detail =
      std::to_string(samples.latencies_ms.size()) + " of " + std::to_string(times_ms.size()) +
      " answered (" + std::to_string(samples.unanswered) + " without a command), median " +
      format_fixed(median_ms, 2) + " ms, p99 " + format_fixed(p99_ms, 2) +
      " ms, largest answered " + largest + "; " + model_note;
  t.check(mode + ": 99th percentile < " + format_fixed(limit_ms, 0) +
              " ms (D-R3), a sample without a command counts as slower",
          p99_ms < limit_ms, detail);
}

}  // namespace

void run_d_t3(TestContext& t, const std::string& host, int port) {
  const DT3Params params = parse_d_t3_params(t.load_json("params.json"));
  const MazeGrid maze = MazeGrid::load(t.path(params.maze_file));
  const std::optional<DistanceMap> steps =
      maze.validate() ? std::optional<DistanceMap>(build_distance_map(maze)) : std::nullopt;
  const Cell start = d_t3_start_cell(maze);
  const bool has_way =
      steps.has_value() &&
      (*steps)[static_cast<std::size_t>(start.row)][static_cast<std::size_t>(start.col)] !=
          kUnreachableSteps;
  const bool valid_modes =
      !params.modes.empty() &&
      std::all_of(params.modes.begin(), params.modes.end(),
                  [](const std::string& m) { return m == "ai" || m == "simple"; });
  const bool is_valid = has_way && valid_modes;
  t.check("fixture: a valid maze with a way from the start to the exit, and the modes ai / simple",
          is_valid, "maze " + maze.maze_id());
  if (!is_valid) {
    return;
  }

  t.require_broker();

  std::optional<AIController> ai_controller;
  std::string model_note = "PID";
  if (std::find(params.modes.begin(), params.modes.end(), "ai") != params.modes.end()) {
    AIController loaded(ONDOS_MODELS_DIR);
    loaded.load(params.model_version);
    model_note = "model " + loaded.model_version().value_or("unknown");
    ai_controller = std::move(loaded);
  }

  struct RetainedGuard {
    std::string host;
    int port;
    ~RetainedGuard() {
      try {
        clear_d_t3_retained(host, port);
      } catch (...) {
      }
    }
  } guard{host, port};

  for (const std::string& mode : params.modes) {
    const DT3Samples samples = run_d_t3_mode(host, port, mode, maze, *steps, params, ai_controller);
    check_d_t3_mode(t, mode, params.p99_limit_ms, samples, mode == "ai" ? model_note : "PID");
  }
}

}  // namespace ondos::auto_controller::test_runner
