// Unit tests for C++ AutoControllerApp (#314).
#include <gtest/gtest.h>

#include <atomic>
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

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

struct Published {
  std::string topic;
  Json fields;
};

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

  void feed_valid_setup(std::string_view mode = "ai", std::string_view maze_id = "maze-1",
                        std::optional<Cell> target_cell = std::nullopt) {
    Json cell_json = nullptr;
    if (target_cell.has_value()) {
      cell_json = Json{{"row", target_cell->row}, {"col", target_cell->col}};
    }
    app->on_platform_variables_spec(
        Json{{"timestamp_s", now_s},
             {"variables", Json::array({Json{{"name", "max_tilt_deg"}, {"value", 10.0}}})}});
    app->on_maze(Json{{"timestamp_s", now_s}, {"maze_id", maze_id}, {"target_cell", cell_json}});
    app->on_distance_map(
        Json{{"timestamp_s", now_s}, {"maze_id", maze_id}, {"target_cell", cell_json}});
    app->on_game_state(Json{{"timestamp_s", now_s},
                             {"state", "playing"},
                             {"mode", mode},
                             {"game_id", "g-1"},
                             {"maze_id", maze_id}});
    app->on_platform_state(Json{{"timestamp_s", now_s},
                                 {"is_e_stop", false},
                                 {"fault", "none"},
                                 {"tilt_x_deg", 0.0},
                                 {"tilt_y_deg", 0.0}});
    app->on_vision_online(Json(true));
  }

  void send_pair(std::int64_t seq, std::string_view maze_id = "maze-1",
                 std::optional<Cell> target_cell = std::nullopt, bool route_first = false) {
    Json cell_json = nullptr;
    if (target_cell.has_value()) {
      cell_json = Json{{"row", target_cell->row}, {"col", target_cell->col}};
    }
    const Json ball = Json{{"timestamp_s", now_s},
                           {"seq", seq},
                           {"is_visible", true},
                           {"x_mm", 5.0},
                           {"y_mm", 5.0},
                           {"vx_mm_s", 0.0},
                           {"vy_mm_s", 0.0}};
    const Json route = Json{
        {"timestamp_s", now_s},
        {"maze_id", maze_id},
        {"target_cell", cell_json},
        {"ball_seq", seq},
        {"status", "valid"},
        {"target_points_mm", Json::array({Json::array({20.0, 5.0}), Json::array({35.0, 5.0})})}};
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

fs::path make_temp_config_path() {
  static std::atomic<int> counter{0};
  const fs::path dir = fs::temp_directory_path() / "ondos_auto_controller_app_test";
  fs::create_directories(dir);
  return dir / ("config_" + std::to_string(counter.fetch_add(1)) + ".json");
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
      Json{{"timestamp_s", h.now_s}, {"state", "ready"}, {"mode", "ai"}, {"game_id", "g"}, {"maze_id", "m1"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kIdle);

  h.app->on_game_state(
      Json{{"timestamp_s", h.now_s}, {"state", "playing"}, {"mode", "glove"}, {"game_id", "g"}, {"maze_id", "m1"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kIdle);

  h.feed_valid_setup("simple", "m1");
  h.app->on_game_state(
      Json{{"timestamp_s", h.now_s}, {"state", "playing"}, {"mode", "ai"}, {"game_id", "g-1"}, {"maze_id", "m1"}});
  h.send_pair(1, "m1");
  EXPECT_TRUE(h.events_on(topics::kAiTargetTilt).empty());
  const auto status_no_model = h.last_on(topics::kAiStatus);
  ASSERT_TRUE(status_no_model.has_value());
  EXPECT_EQ(status_no_model->fields.at("status").get<std::string>(), "no_model");

  h.app->on_platform_state(Json{{"timestamp_s", h.now_s}, {"is_e_stop", true}, {"fault", "none"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kEStop);

  h.app->on_platform_state(
      Json{{"timestamp_s", h.now_s}, {"is_e_stop", false}, {"fault", "motor"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kFault);

  h.now_s += 0.15;
  h.app->on_game_state(
      Json{{"timestamp_s", h.now_s}, {"state", "playing"}, {"mode", "simple"}, {"game_id", "g-1"}, {"maze_id", "m1"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kStalePlatform);

  h.app->on_platform_state(
      Json{{"timestamp_s", h.now_s}, {"is_e_stop", false}, {"fault", "none"}});
  EXPECT_EQ(h.app->tick().status, msg::AiStatus::kBallLost);
}

TEST(AutoControllerAppTest, EnforcesTargetCellAndMazeMatching) {
  AutoControllerApp::Options opts;
  opts.load_default_model = false;
  AppHarness h(std::move(opts));
  h.feed_valid_setup("simple", "maze-cell", Cell{1, 2});

  // Mismatched distance_map target_cell triggers no_maze.
  h.app->on_distance_map(Json{{"timestamp_s", h.now_s}, {"maze_id", "maze-cell"}, {"target_cell", nullptr}});
  h.send_pair(1, "maze-cell", Cell{1, 2});
  EXPECT_TRUE(h.events_on(topics::kControlTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "no_maze");

  // Matching distance_map but mismatched plan/route target_cell triggers no_path.
  h.app->on_distance_map(Json{{"timestamp_s", h.now_s},
                              {"maze_id", "maze-cell"},
                              {"target_cell", Json{{"row", 1}, {"col", 2}}}});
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
  h.feed_valid_setup("simple", "maze-1");

  h.send_pair(1, "maze-1", std::nullopt, /*route_first=*/true);
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);

  // Duplicate delivery of same ball_seq does not double-publish.
  h.app->on_ball(Json{{"timestamp_s", h.now_s},
                       {"seq", 1},
                       {"is_visible", true},
                       {"x_mm", 5.0},
                       {"y_mm", 5.0},
                       {"vx_mm_s", 0.0},
                       {"vy_mm_s", 0.0}});
  EXPECT_EQ(h.events_on(topics::kControlTargetTilt).size(), 1U);

  // Next ball arrives 3 ms before its plan/route: tick() must still report active.
  h.now_s += 0.003;
  h.app->on_ball(Json{{"timestamp_s", h.now_s},
                       {"seq", 2},
                       {"is_visible", true},
                       {"x_mm", 6.0},
                       {"y_mm", 5.0},
                       {"vx_mm_s", 1.0},
                       {"vy_mm_s", 0.0}});
  const msg::AiStatusMessage msg_status = h.app->tick();
  EXPECT_EQ(msg_status.status, msg::AiStatus::kActive);
}

TEST(AutoControllerAppTest, ValidatesVariablesRepliesAndDefersModelSwitch) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  const auto initial_model = h.app->model_version();
  ASSERT_TRUE(initial_model.has_value());

  // Clamped PID change replies kDone with limitation note.
  h.app->on_pid_variables(
      Json{{"request_id", "req-pid-1"}, {"pid_kp_deg_per_mm", 99.0}});
  const auto pid_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(pid_reply.has_value());
  EXPECT_EQ(pid_reply->fields.at("request_id").get<std::string>(), "req-pid-1");
  EXPECT_EQ(pid_reply->fields.at("result").get<std::string>(), "done");
  ASSERT_TRUE(pid_reply->fields.contains("reason"));
  EXPECT_DOUBLE_EQ(h.app->pid_settings().at("pid_kp_deg_per_mm").get<double>(), 2.0);

  // Wrong variable type replies kRejected.
  h.app->on_pid_variables(
      Json{{"request_id", "req-pid-bad"}, {"pid_kp_deg_per_mm", "invalid"}});
  const auto bad_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(bad_reply.has_value());
  EXPECT_EQ(bad_reply->fields.at("request_id").get<std::string>(), "req-pid-bad");
  EXPECT_EQ(bad_reply->fields.at("result").get<std::string>(), "rejected");

  // Unknown model version fails cleanly.
  h.app->on_ai_variables(
      Json{{"request_id", "req-model-missing"}, {"model_version", "ppo-19990101-9"}});
  const auto missing_reply = h.last_on(topics::sys_reply("auto_controller"));
  ASSERT_TRUE(missing_reply.has_value());
  EXPECT_EQ(missing_reply->fields.at("result").get<std::string>(), "failed");
  EXPECT_EQ(h.app->model_version(), initial_model);

  // Requesting a valid model mid-game defers switch until setup/ready.
  h.feed_valid_setup("ai", "maze-1");
  const std::string alt_model = "bc-20261201-1";
  h.app->on_ai_variables(
      Json{{"request_id", "req-model-switch"}, {"model_version", alt_model}});
  EXPECT_EQ(h.app->model_version(), initial_model);

  h.now_s += 0.01;
  h.app->on_game_state(
      Json{{"timestamp_s", h.now_s}, {"state", "ready"}, {"mode", "ai"}, {"game_id", "g-2"}, {"maze_id", "maze-1"}});
  EXPECT_EQ(h.app->model_version(), std::optional<std::string>(alt_model));
}

TEST(AutoControllerAppTest, PersistsAndRestoresConfigAcrossRestarts) {
  const fs::path cfg_path = make_temp_config_path();
  fs::remove(cfg_path);

  {
    AutoControllerApp::Options opts;
    opts.config_path = cfg_path;
    opts.load_default_model = true;
    AppHarness h(std::move(opts));
    h.app->on_pid_variables(Json{{"pid_kp_deg_per_mm", 0.35}});
    h.app->on_ai_variables(
        Json{{"model_version", "bc-20261201-1"}, {"tilt_scale_pct", 60.0}, {"action_smoothing_pct", 25.0}});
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

  fs::remove(cfg_path);
}

TEST(AutoControllerAppTest, IgnoresReplayMessagesAndRecoversFromFaultyBall) {
  AutoControllerApp::Options opts;
  opts.load_default_model = true;
  AppHarness h(std::move(opts));
  h.feed_valid_setup("ai", "maze-1");

  h.app->on_game_state(Json{{"writer", "replay"},
                             {"timestamp_s", h.now_s},
                             {"state", "e_stop"},
                             {"mode", "glove"}});
  EXPECT_EQ(h.events_on(topics::kAiStatus).size(), 0U);

  // Empty/non-finite route points trigger no_path safely without publishing a command.
  h.app->on_ball(Json{{"timestamp_s", h.now_s},
                       {"seq", 10},
                       {"is_visible", true},
                       {"x_mm", 1.0},
                       {"y_mm", 2.0},
                       {"vx_mm_s", 0.0},
                       {"vy_mm_s", 0.0}});
  h.app->on_route(Json{{"timestamp_s", h.now_s},
                        {"maze_id", "maze-1"},
                        {"target_cell", nullptr},
                        {"ball_seq", 10},
                        {"status", "valid"},
                        {"target_points_mm", Json::array()}});
  EXPECT_TRUE(h.events_on(topics::kAiTargetTilt).empty());
  EXPECT_EQ(h.last_on(topics::kAiStatus)->fields.at("status").get<std::string>(), "no_path");
}

}  // namespace
}  // namespace ondos::auto_controller::testing
