// Unit tests for C++ AutoControllerApp (#314).
#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

struct Published {
  std::string topic;
  Json fields;
};

template <typename Message>
Delivered<Message> wrap_delivered(Message message, double ts, std::uint64_t seq = 1) {
  Delivered<Message> out;
  out.envelope.timestamp_s = ts;
  out.envelope.seq = seq;
  out.envelope.version = 1;
  out.t_recv_s = ts;
  out.message = std::move(message);
  return out;
}

msg::VariablesSpec make_platform_spec(double max_tilt_deg) {
  msg::VariableSpecEntry entry;
  entry.name = "max_tilt_deg";
  entry.value = max_tilt_deg;
  entry.default_value = max_tilt_deg;
  msg::VariablesSpec spec;
  spec.variables.push_back(std::move(entry));
  return spec;
}

msg::GameState make_game_state(msg::State state, msg::Mode mode, std::string game_id,
                               std::string maze_id) {
  msg::GameState msg;
  msg.state = state;
  msg.mode = mode;
  msg.game_id = std::move(game_id);
  msg.maze_id = std::move(maze_id);
  return msg;
}

msg::PlatformState make_platform_state(bool is_e_stop = false, msg::Fault fault = msg::Fault::kNone) {
  msg::PlatformState msg;
  msg.is_e_stop = is_e_stop;
  msg.fault = fault;
  return msg;
}

msg::VisionMaze make_maze(std::string maze_id, std::optional<Cell> target_cell = std::nullopt) {
  msg::VisionMaze msg;
  msg.maze_id = std::move(maze_id);
  msg.target_cell = target_cell;
  return msg;
}

msg::PlanDistanceMap make_distance_map(std::string maze_id,
                                       std::optional<Cell> target_cell = std::nullopt) {
  msg::PlanDistanceMap msg;
  msg.maze_id = std::move(maze_id);
  msg.target_cell = target_cell;
  return msg;
}

msg::VisionBall make_ball(double x_mm, double y_mm, bool is_visible = true) {
  msg::VisionBall msg;
  msg.x_mm = x_mm;
  msg.y_mm = y_mm;
  msg.is_visible = is_visible;
  return msg;
}

msg::PlanRoute make_route(std::int64_t ball_seq, std::string maze_id,
                          std::optional<Cell> target_cell = std::nullopt,
                          msg::RouteStatus status = msg::RouteStatus::kValid,
                          std::vector<BoardPoint> points = {{20.0, 5.0}, {35.0, 5.0}}) {
  msg::PlanRoute msg;
  msg.ball_seq = ball_seq;
  msg.maze_id = std::move(maze_id);
  msg.target_cell = target_cell;
  msg.status = status;
  msg.target_points_mm = std::move(points);
  return msg;
}

class AppHarness {
 public:
  explicit AppHarness(AutoControllerApp::Options options = {}, double initial_time_s = 100.0)
      : now_s(initial_time_s) {
    if (options.models_dir.empty()) {
      options.models_dir = fs::path(ONDOS_MODELS_DIR);
    }
    app = std::make_unique<AutoControllerApp>(
        [this](std::string_view topic, const Json& fields) {
          published.push_back(Published{std::string(topic), fields});
        },
        [this]() { return now_s; },
        std::move(options));
    app->start();
  }

  std::vector<Published> events_on(std::string_view topic) const {
    std::vector<Published> out;
    for (const Published& item : published) {
      if (item.topic == topic) {
        out.push_back(item);
      }
    }
    return out;
  }

  std::optional<Published> last_on(std::string_view topic) const {
    for (auto it = published.rbegin(); it != published.rend(); ++it) {
      if (it->topic == topic) {
        return *it;
      }
    }
    return std::nullopt;
  }

  void feed_valid_setup(msg::Mode mode = msg::Mode::kAi, std::string maze_id = "maze-1",
                        std::optional<Cell> target_cell = std::nullopt) {
    app->on_platform_variables_spec(make_platform_spec(10.0));
    app->on_maze(wrap_delivered(make_maze(maze_id, target_cell), now_s));
    app->on_distance_map(wrap_delivered(make_distance_map(maze_id, target_cell), now_s));
    app->on_game_state(
        wrap_delivered(make_game_state(msg::State::kPlaying, mode, "g-1", maze_id), now_s));
    app->on_platform_state(wrap_delivered(make_platform_state(), now_s));
    app->on_vision_online(true);
  }

  void send_pair(std::int64_t seq, std::string maze_id = "maze-1",
                 std::optional<Cell> target_cell = std::nullopt, bool route_first = false) {
    const auto ball = wrap_delivered(make_ball(5.0, 5.0), now_s, static_cast<std::uint64_t>(seq));
    const auto route = wrap_delivered(make_route(seq, std::move(maze_id), target_cell), now_s);
    if (route_first) {
      app->on_route(route);
      app->on_ball(ball);
    } else {
      app->on_ball(ball);
      app->on_route(route);
    }
  }

  double now_s;
  std::vector<Published> published;
  std::unique_ptr<AutoControllerApp> app;
};

fs::path make_temp_dir(std::string_view suffix) {
  static std::atomic<int> counter{0};
  const fs::path dir = fs::temp_directory_path() /
                       ("ondos_auto_controller_app_test_" + std::string(suffix) + "_" +
                        std::to_string(counter.fetch_add(1)));
  fs::create_directories(dir);
  return dir;
}

TEST(AutoControllerAppTest, PublishesInitialVariablesSpecsFromRulesAndModels) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));

  const auto ai_spec = h.last_on(topics::variables_spec("ai"));
  ASSERT_TRUE(ai_spec.has_value());
  bool found_model_var = false;
  for (const Json& entry : ai_spec->fields.at("variables")) {
    if (entry.at("name").get<std::string>() == "model_version") {
      found_model_var = true;
      EXPECT_FALSE(entry.at("choices").empty());
      EXPECT_NE(entry.at("value").get<std::string>(), "none");
    }
  }
  EXPECT_TRUE(found_model_var);

  const auto pid_spec = h.last_on(topics::variables_spec("pid"));
  ASSERT_TRUE(pid_spec.has_value());
  EXPECT_EQ(pid_spec->fields.at("variables").size(), 4U);
}

TEST(AutoControllerAppTest, RejectsInvalidAndStaleInputsWithExpectedAiStatus) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));

  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kStaleGame);

  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kReady, msg::Mode::kAi, "g", "m1"), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kIdle);

  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kPlaying, msg::Mode::kGlove, "g", "m1"), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kIdle);

  h.feed_valid_setup(msg::Mode::kSimple, "m1");
  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kPlaying, msg::Mode::kAi, "g-1", "m1"), h.now_s));
  h.send_pair(1, "m1");
  EXPECT_TRUE(h.events_on(topics::kAiTargetTilt).empty());
  const auto status_no_model = h.last_on(topics::kAiStatus);
  ASSERT_TRUE(status_no_model.has_value());
  EXPECT_EQ(status_no_model->fields.at("status").get<std::string>(), "no_model");

  h.app->on_platform_state(wrap_delivered(make_platform_state(/*is_e_stop=*/true), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kEStop);

  h.app->on_platform_state(
      wrap_delivered(make_platform_state(/*is_e_stop=*/false, msg::Fault::kMotor), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kFault);

  h.now_s += 0.15;
  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kPlaying, msg::Mode::kSimple, "g-1", "m1"), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kStalePlatform);

  h.app->on_platform_state(wrap_delivered(make_platform_state(), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kBallLost);
}

TEST(AutoControllerAppTest, EnforcesTargetCellAndMazeMatching) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kSimple, "maze-cell", Cell{1, 2});

  // Mismatched distance_map target_cell triggers no_maze.
  h.app->on_distance_map(wrap_delivered(make_distance_map("maze-cell", std::nullopt), h.now_s));
  h.send_pair(1, "maze-cell", Cell{1, 2});
  EXPECT_TRUE(h.events_on(topics::kControlTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "no_maze");

  // Matching distance_map but mismatched plan/route target_cell triggers no_path.
  h.app->on_distance_map(wrap_delivered(make_distance_map("maze-cell", Cell{1, 2}), h.now_s));
  h.send_pair(2, "maze-cell", Cell{0, 0});
  EXPECT_TRUE(h.events_on(topics::kControlTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "no_path");

  // Matching maze, distance_map, and route target_cell succeeds.
  h.send_pair(3, "maze-cell", Cell{1, 2});
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "active");
}

TEST(AutoControllerAppTest, KeepsActiveDuringTransitGraceAndDeduplicatesPairs) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kSimple, "maze-1");

  h.send_pair(1, "maze-1", std::nullopt, /*route_first=*/true);
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);

  // Duplicate delivery of same ball_seq does not double-publish.
  h.app->on_ball(wrap_delivered(make_ball(5.0, 5.0), h.now_s, /*seq=*/1));
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);

  // Next ball arrives 3 ms before its plan/route: tick() must still report active.
  h.now_s += 0.003;
  h.app->on_ball(wrap_delivered(make_ball(6.0, 5.0), h.now_s, /*seq=*/2));
  const msg::AiStatusMessage msg_status = h.app->tick();
  EXPECT_EQ(msg_status.status, msg::AiStatus::kActive);
}

TEST(AutoControllerAppTest, ValidatesVariablesRejectsUnknownModelAndDefersSwitch) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  const auto initial_model = h.app->model_version();
  ASSERT_TRUE(initial_model.has_value());

  // Clamped PID change replies kDone with limitation note.
  h.app->on_pid_variables(Json{{"request_id", "req-pid-1"}, {"pid_kp_deg_per_mm", 99.0}});
  const auto pid_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(pid_reply.has_value());
  EXPECT_EQ(pid_reply->fields.at("request_id").get<std::string>(), "req-pid-1");
  EXPECT_EQ(pid_reply->fields.at("result").get<std::string>(), "done");
  ASSERT_TRUE(pid_reply->fields.contains("reason"));
  EXPECT_DOUBLE_EQ(h.app->pid_settings().at("pid_kp_deg_per_mm").get<double>(), 2.0);

  // Wrong variable type replies kRejected.
  h.app->on_pid_variables(Json{{"request_id", "req-pid-bad"}, {"pid_kp_deg_per_mm", "invalid"}});
  const auto bad_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(bad_reply.has_value());
  EXPECT_EQ(bad_reply->fields.at("request_id").get<std::string>(), "req-pid-bad");
  EXPECT_EQ(bad_reply->fields.at("result").get<std::string>(), "rejected");

  // Unknown model_version replies kRejected without applying numeric fields in the same message.
  const double prev_tilt_scale = h.app->ai_settings().at("tilt_scale_pct").get<double>();
  h.app->on_ai_variables(Json{{"request_id", "req-model-unknown-idle"},
                               {"model_version", "ppo-19990101-9"},
                               {"tilt_scale_pct", 55.0}});
  const auto unknown_idle = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(unknown_idle.has_value());
  EXPECT_EQ(unknown_idle->fields.at("result").get<std::string>(), "rejected");
  EXPECT_EQ(h.app->model_version(), initial_model);
  EXPECT_DOUBLE_EQ(h.app->ai_settings().at("tilt_scale_pct").get<double>(), prev_tilt_scale);

  // Unknown model_version during play is also kRejected and leaves state untouched.
  h.feed_valid_setup(msg::Mode::kAi, "maze-1");
  h.app->on_ai_variables(Json{{"request_id", "req-model-unknown-play"},
                               {"model_version", "ppo-19990101-9"},
                               {"tilt_scale_pct", 45.0}});
  const auto unknown_play = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(unknown_play.has_value());
  EXPECT_EQ(unknown_play->fields.at("result").get<std::string>(), "rejected");
  EXPECT_DOUBLE_EQ(h.app->ai_settings().at("tilt_scale_pct").get<double>(), prev_tilt_scale);

  // Requesting a valid model mid-game replies accepted, then done when applied in setup/ready.
  const std::string alt_model = "bc-20261201-1";
  h.app->on_ai_variables(Json{{"request_id", "req-model-switch"}, {"model_version", alt_model}});
  EXPECT_EQ(h.app->model_version(), initial_model);
  const auto deferred_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(deferred_reply.has_value());
  EXPECT_EQ(deferred_reply->fields.at("request_id").get<std::string>(), "req-model-switch");
  EXPECT_EQ(deferred_reply->fields.at("result").get<std::string>(), "accepted");
  ASSERT_TRUE(deferred_reply->fields.contains("reason"));
  EXPECT_NE(deferred_reply->fields.at("reason").get<std::string>().find("applied at the next game"),
            std::string::npos);

  h.now_s += 0.01;
  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kReady, msg::Mode::kAi, "g-2", "maze-1"), h.now_s));
  EXPECT_EQ(h.app->model_version(), std::optional<std::string>(alt_model));
  const auto applied_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(applied_reply.has_value());
  EXPECT_EQ(applied_reply->fields.at("request_id").get<std::string>(), "req-model-switch");
  EXPECT_EQ(applied_reply->fields.at("result").get<std::string>(), "done");
}

TEST(AutoControllerAppTest, DeferredModelSwitchRepliesFailedIfModelRemovedBeforeNextGame) {
  const fs::path src_models(ONDOS_MODELS_DIR);
  const fs::path tmp_models = make_temp_dir("deferred_removed");
  for (const std::string_view name : {"ppo-20261201-2", "bc-20261201-1"}) {
    fs::copy_file(src_models / (std::string(name) + ".json"),
                  tmp_models / (std::string(name) + ".json"));
    fs::copy_file(src_models / (std::string(name) + ".weights.json"),
                  tmp_models / (std::string(name) + ".weights.json"));
  }

  AutoControllerApp::Options opts;
  opts.models_dir = tmp_models;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  ASSERT_EQ(h.app->model_version(), std::optional<std::string>("ppo-20261201-2"));

  h.feed_valid_setup(msg::Mode::kAi, "maze-1");
  h.app->on_ai_variables(
      Json{{"request_id", "req-deferred-fail"}, {"model_version", "bc-20261201-1"}});
  const auto accepted = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(accepted.has_value());
  EXPECT_EQ(accepted->fields.at("request_id").get<std::string>(), "req-deferred-fail");
  EXPECT_EQ(accepted->fields.at("result").get<std::string>(), "accepted");

  fs::remove(tmp_models / "bc-20261201-1.json");
  h.now_s += 0.01;
  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kReady, msg::Mode::kAi, "g-2", "maze-1"), h.now_s));

  EXPECT_EQ(h.app->model_version(), std::optional<std::string>("ppo-20261201-2"));
  const auto failed = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(failed.has_value());
  EXPECT_EQ(failed->fields.at("request_id").get<std::string>(), "req-deferred-fail");
  EXPECT_EQ(failed->fields.at("result").get<std::string>(), "failed");
  ASSERT_TRUE(failed->fields.contains("reason"));

  fs::remove_all(tmp_models);
}

TEST(AutoControllerAppTest, SupersededDeferredModelRequestRepliesFailedThenSecondDone) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  const auto initial_model = h.app->model_version();
  ASSERT_TRUE(initial_model.has_value());

  h.feed_valid_setup(msg::Mode::kAi, "maze-1");

  h.app->on_ai_variables(
      Json{{"request_id", "req-first"}, {"model_version", "bc-20261201-1"}});
  h.app->on_ai_variables(
      Json{{"request_id", "req-second"}, {"model_version", "ppo-20261201-2"}});

  EXPECT_EQ(h.app->model_version(), initial_model);

  const auto replies_mid = h.events_on(topics::sys_reply("auto_controller"));
  ASSERT_EQ(replies_mid.size(), 3U);
  EXPECT_EQ(replies_mid[0].fields.at("request_id").get<std::string>(), "req-first");
  EXPECT_EQ(replies_mid[0].fields.at("result").get<std::string>(), "accepted");
  EXPECT_EQ(replies_mid[1].fields.at("request_id").get<std::string>(), "req-first");
  EXPECT_EQ(replies_mid[1].fields.at("result").get<std::string>(), "failed");
  EXPECT_EQ(replies_mid[2].fields.at("request_id").get<std::string>(), "req-second");
  EXPECT_EQ(replies_mid[2].fields.at("result").get<std::string>(), "accepted");

  h.now_s += 0.01;
  h.app->on_game_state(
      wrap_delivered(make_game_state(msg::State::kReady, msg::Mode::kAi, "g-2", "maze-1"), h.now_s));

  const auto replies_after = h.events_on(topics::sys_reply("auto_controller"));
  ASSERT_EQ(replies_after.size(), 4U);
  EXPECT_EQ(replies_after[3].fields.at("request_id").get<std::string>(), "req-second");
  EXPECT_EQ(replies_after[3].fields.at("result").get<std::string>(), "done");
  EXPECT_EQ(h.app->model_version(), std::optional<std::string>("ppo-20261201-2"));
}

TEST(AutoControllerAppTest, CorruptListedModelRepliesFailedWithoutMutatingNumericSettings) {
  const fs::path tmp_models = make_temp_dir("corrupt_models");
  {
    std::ofstream(tmp_models / "ppo-20261201-1.json") << "{not valid json";
    std::ofstream(tmp_models / "ppo-20261201-1.weights.json") << "{}";
  }

  AutoControllerApp::Options opts;
  opts.models_dir = tmp_models;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));

  h.app->on_ai_variables(Json{{"request_id", "req-corrupt"},
                               {"model_version", "ppo-20261201-1"},
                               {"tilt_scale_pct", 40.0}});
  const auto reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(reply.has_value());
  EXPECT_EQ(reply->fields.at("result").get<std::string>(), "failed");
  EXPECT_FALSE(h.app->model_version().has_value());
  EXPECT_DOUBLE_EQ(h.app->ai_settings().at("tilt_scale_pct").get<double>(), 100.0);

  fs::remove_all(tmp_models);
}

TEST(AutoControllerAppTest, PersistsAndRestoresConfigAcrossRestarts) {
  const fs::path tmp_dir = make_temp_dir("persist");
  const fs::path cfg_path = tmp_dir / "config.json";

  {
    AutoControllerApp::Options opts;
    opts.config_path = cfg_path;
    opts.load_default_model = true;
    AppHarness h(std::move(opts));
    h.app->on_pid_variables(Json{{"pid_kp_deg_per_mm", 0.35}});
    h.app->on_ai_variables(Json{{"model_version", "bc-20261201-1"},
                                {"tilt_scale_pct", 60.0},
                                {"action_smoothing_pct", 25.0}});
    EXPECT_TRUE(fs::exists(cfg_path));
  }

  {
    AutoControllerApp::Options opts;
    opts.config_path = cfg_path;
    opts.load_default_model = true;
    AppHarness restored(std::move(opts));
    EXPECT_DOUBLE_EQ(restored.app->pid_settings().at("pid_kp_deg_per_mm").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(restored.app->ai_settings().at("tilt_scale_pct").get<double>(), 60.0);
    EXPECT_DOUBLE_EQ(restored.app->ai_settings().at("action_smoothing_pct").get<double>(), 25.0);
    EXPECT_EQ(restored.app->model_version(), std::optional<std::string>("bc-20261201-1"));
  }

  fs::remove_all(tmp_dir);
}

TEST(AutoControllerAppTest, HandlesEmptyRouteGracefullyWithoutCommand) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kAi, "maze-1");

  h.app->on_ball(wrap_delivered(make_ball(1.0, 2.0), h.now_s, /*seq=*/10));
  h.app->on_route(wrap_delivered(make_route(10, "maze-1", std::nullopt, msg::RouteStatus::kValid, {}),
                                 h.now_s));
  EXPECT_TRUE(h.events_on(topics::kAiTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "no_path");
}

TEST(AutoControllerAppTest, DefaultConstructedAppTickDoesNotThrow) {
  AutoControllerApp app;
  EXPECT_NO_THROW({
    const msg::AiStatusMessage status = app.tick();
    EXPECT_EQ(status.status, msg::AiStatus::kStaleGame);
  });
}

TEST(AutoControllerAppTest, ControllerFaultReportsFaultAndRecoversOnNextValidSeq) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kSimple, "maze-1");

  // Non-finite ball triggers PID exception -> fault with zero command.
  const auto bad_ball = wrap_delivered(
      make_ball(std::numeric_limits<double>::quiet_NaN(), 5.0), h.now_s, /*seq=*/1);
  h.app->on_ball(bad_ball);
  h.app->on_route(wrap_delivered(make_route(1, "maze-1"), h.now_s));
  EXPECT_TRUE(h.events_on(topics::kControlTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "fault");

  // Next valid ball replaces latest_ball_, but tick() stays fault until a cycle succeeds.
  h.now_s += 0.01;
  h.app->on_ball(wrap_delivered(make_ball(5.0, 5.0), h.now_s, /*seq=*/2));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kFault);

  h.app->on_route(wrap_delivered(make_route(2, "maze-1"), h.now_s));
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "active");
}

TEST(AutoControllerAppTest, VisionOfflineResetsControllersAndReportsBallLost) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kSimple, "maze-1");

  // Two steps build up a non-zero PID integral (dt = 0.05 s, error_x = 15 mm).
  h.send_pair(1, "maze-1");
  h.now_s += 0.05;
  h.send_pair(2, "maze-1");
  const auto before_offline = h.events_on(topics::kControlTargetTilt);
  ASSERT_EQ(before_offline.size(), 2U);
  const double baseline_x = before_offline[0].fields.at("target_tilt_x_deg").get<double>();
  const double with_integral_x = before_offline[1].fields.at("target_tilt_x_deg").get<double>();
  EXPECT_GT(with_integral_x, baseline_x);

  h.app->on_vision_online(false);
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kBallLost);

  // Coming back online starts from a reset integral (matches first P-only sample).
  h.app->on_vision_online(true);
  h.now_s += 0.05;
  h.send_pair(3, "maze-1");
  const auto after_online = h.events_on(topics::kControlTargetTilt);
  ASSERT_EQ(after_online.size(), 3U);
  EXPECT_DOUBLE_EQ(after_online[2].fields.at("target_tilt_x_deg").get<double>(), baseline_x);
}

TEST(AutoControllerAppTest, TargetCellChangeInOnMazeResetsRouteCacheAndControllers) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup(msg::Mode::kSimple, "maze-1", Cell{0, 1});

  h.send_pair(1, "maze-1", Cell{0, 1});
  h.now_s += 0.05;
  h.send_pair(2, "maze-1", Cell{0, 1});
  const auto before = h.events_on(topics::kControlTargetTilt);
  ASSERT_EQ(before.size(), 2U);
  const double baseline_x = before[0].fields.at("target_tilt_x_deg").get<double>();
  EXPECT_GT(before[1].fields.at("target_tilt_x_deg").get<double>(), baseline_x);

  // Same maze_id, changed target_cell must reset cached route state and PID integral.
  h.now_s += 0.02;
  h.app->on_maze(wrap_delivered(make_maze("maze-1", Cell{1, 1}), h.now_s));
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kNoMaze);

  h.app->on_distance_map(wrap_delivered(make_distance_map("maze-1", Cell{1, 1}), h.now_s));
  h.send_pair(3, "maze-1", Cell{1, 1});
  const auto after = h.events_on(topics::kControlTargetTilt);
  ASSERT_EQ(after.size(), 3U);
  EXPECT_DOUBLE_EQ(after[2].fields.at("target_tilt_x_deg").get<double>(), baseline_x);
}

TEST(AutoControllerAppTest, PauseResetsPidIntegralAndAiPreviousAction) {
  // PID integral reset on pause.
  {
    AutoControllerApp::Options opts;
    opts.load_default_model = false;
    AppHarness h(std::move(opts));
    h.feed_valid_setup(msg::Mode::kSimple, "maze-1");

    h.send_pair(1, "maze-1");
    h.now_s += 0.05;
    h.send_pair(2, "maze-1");
    const auto before_pause = h.events_on(topics::kControlTargetTilt);
    ASSERT_EQ(before_pause.size(), 2U);
    const double baseline_x = before_pause[0].fields.at("target_tilt_x_deg").get<double>();
    EXPECT_GT(before_pause[1].fields.at("target_tilt_x_deg").get<double>(), baseline_x);

    h.app->on_game_state(
        wrap_delivered(make_game_state(msg::State::kPaused, msg::Mode::kSimple, "g-1", "maze-1"),
                       h.now_s));
    EXPECT_EQ(h.app->tick().status, msg::AiStatus::kIdle);

    h.now_s += 0.05;
    h.app->on_game_state(
        wrap_delivered(make_game_state(msg::State::kPlaying, msg::Mode::kSimple, "g-1", "maze-1"),
                       h.now_s));
    h.send_pair(3, "maze-1");
    const auto after_pause = h.events_on(topics::kControlTargetTilt);
    ASSERT_EQ(after_pause.size(), 3U);
    EXPECT_DOUBLE_EQ(after_pause[2].fields.at("target_tilt_x_deg").get<double>(), baseline_x);
  }

  // AI previous_action and OutputShaper reset on pause (with high smoothing, identical input after
  // pause must match the very first unsmoothed output).
  {
    AutoControllerApp::Options opts;
    opts.load_default_model = true;
    AppHarness h(std::move(opts));
    h.feed_valid_setup(msg::Mode::kAi, "maze-1");
    h.app->on_ai_variables(Json{{"action_smoothing_pct", 80.0}});

    h.send_pair(1, "maze-1");
    const auto first = h.events_on(topics::kAiTargetTilt);
    ASSERT_EQ(first.size(), 1U);
    const double first_x = first[0].fields.at("target_tilt_x_deg").get<double>();
    const double first_y = first[0].fields.at("target_tilt_y_deg").get<double>();

    h.app->on_game_state(
        wrap_delivered(make_game_state(msg::State::kPaused, msg::Mode::kAi, "g-1", "maze-1"),
                       h.now_s));
    h.now_s += 0.05;
    h.app->on_game_state(
        wrap_delivered(make_game_state(msg::State::kPlaying, msg::Mode::kAi, "g-1", "maze-1"),
                       h.now_s));
    h.send_pair(2, "maze-1");
    const auto resumed = h.events_on(topics::kAiTargetTilt);
    ASSERT_EQ(resumed.size(), 2U);
    EXPECT_DOUBLE_EQ(resumed[1].fields.at("target_tilt_x_deg").get<double>(), first_x);
    EXPECT_DOUBLE_EQ(resumed[1].fields.at("target_tilt_y_deg").get<double>(), first_y);
  }
}

}  // namespace
}  // namespace ondos::auto_controller::testing
