// Comparison test of C++ AutoControllerApp against Python AutoControllerApp golden trace (#314).
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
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

constexpr double kPidToleranceDeg = 1e-9;
constexpr double kAiToleranceDeg = 1e-5;

struct PublishedEvent {
  std::string topic;
  Json fields;
};

template <typename Message>
Delivered<Message> parse_delivered(const Json& raw) {
  CheckLog env_log;
  const auto envelope = parse_envelope(raw, env_log);
  EXPECT_FALSE(env_log.is_rejected()) << env_log.rejection;
  EXPECT_TRUE(envelope.has_value());

  CheckLog msg_log;
  const auto msg = parse_message<Message>(raw, msg_log);
  EXPECT_FALSE(msg_log.is_rejected()) << msg_log.rejection;
  EXPECT_TRUE(msg.has_value());

  return Delivered<Message>{*envelope, *msg, envelope->timestamp_s, false};
}

void dispatch_golden_message(AutoControllerApp& app, std::string_view topic, const Json& raw) {
  if (topic == topics::kVisionBall) {
    app.on_ball(parse_delivered<msg::VisionBall>(raw));
  } else if (topic == topics::kVisionMaze) {
    app.on_maze(parse_delivered<msg::VisionMaze>(raw));
  } else if (topic == topics::kPlanDistanceMap) {
    app.on_distance_map(parse_delivered<msg::PlanDistanceMap>(raw));
  } else if (topic == topics::kPlanRoute) {
    app.on_route(parse_delivered<msg::PlanRoute>(raw));
  } else if (topic == topics::kPlatformState) {
    app.on_platform_state(parse_delivered<msg::PlatformState>(raw));
  } else if (topic == topics::kGameState) {
    app.on_game_state(parse_delivered<msg::GameState>(raw));
  } else if (topic == topics::variables_spec("platform")) {
    CheckLog log;
    const auto spec = parse_message<msg::VariablesSpec>(raw, log);
    ASSERT_FALSE(log.is_rejected()) << log.rejection;
    ASSERT_TRUE(spec.has_value());
    app.on_platform_variables_spec(*spec);
  } else if (topic == topics::cs_variables("ai")) {
    app.on_ai_variables(raw);
  } else if (topic == topics::cs_variables("pid")) {
    app.on_pid_variables(raw);
  } else if (topic == topics::sys_online("vision")) {
    ASSERT_TRUE(raw.is_boolean());
    app.on_vision_online(raw.get<bool>());
  } else {
    FAIL() << "unexpected topic in golden trace: " << topic;
  }
}

const Json* find_variable(const Json& spec_fields, std::string_view name) {
  const Json& vars = spec_fields.at("variables");
  for (const Json& entry : vars) {
    if (entry.contains("name") && entry["name"].is_string() &&
        entry["name"].get<std::string>() == name) {
      return &entry;
    }
  }
  return nullptr;
}

void check_emitted_event(const PublishedEvent& got, const Json& expected) {
  const std::string exp_topic = expected.at("topic").get<std::string>();
  const Json& exp_fields = expected.at("fields");
  ASSERT_EQ(got.topic, exp_topic);

  if (exp_topic == topics::kControlTargetTilt) {
    EXPECT_EQ(got.fields.at("ball_seq").get<std::int64_t>(),
              exp_fields.at("ball_seq").get<std::int64_t>());
    EXPECT_EQ(got.fields.at("maze_id").get<std::string>(),
              exp_fields.at("maze_id").get<std::string>());
    EXPECT_NEAR(got.fields.at("target_tilt_x_deg").get<double>(),
                exp_fields.at("target_tilt_x_deg").get<double>(), kPidToleranceDeg);
    EXPECT_NEAR(got.fields.at("target_tilt_y_deg").get<double>(),
                exp_fields.at("target_tilt_y_deg").get<double>(), kPidToleranceDeg);
    return;
  }

  if (exp_topic == topics::kAiTargetTilt) {
    EXPECT_EQ(got.fields.at("ball_seq").get<std::int64_t>(),
              exp_fields.at("ball_seq").get<std::int64_t>());
    EXPECT_EQ(got.fields.at("maze_id").get<std::string>(),
              exp_fields.at("maze_id").get<std::string>());
    EXPECT_EQ(got.fields.at("model_version").get<std::string>(),
              exp_fields.at("model_version").get<std::string>());
    EXPECT_NEAR(got.fields.at("target_tilt_x_deg").get<double>(),
                exp_fields.at("target_tilt_x_deg").get<double>(), kAiToleranceDeg);
    EXPECT_NEAR(got.fields.at("target_tilt_y_deg").get<double>(),
                exp_fields.at("target_tilt_y_deg").get<double>(), kAiToleranceDeg);
    return;
  }

  if (exp_topic == topics::kAiStatus) {
    EXPECT_EQ(got.fields.at("status").get<std::string>(), exp_fields.at("status").get<std::string>());
    EXPECT_EQ(got.fields.at("active_controller").get<std::string>(),
              exp_fields.at("active_controller").get<std::string>());
    EXPECT_EQ(got.fields.at("policy"), exp_fields.at("policy"));
    EXPECT_EQ(got.fields.at("model_version"), exp_fields.at("model_version"));
    ASSERT_EQ(got.fields.at("target_points_mm").size(), exp_fields.at("target_points_mm").size());
    for (std::size_t i = 0; i < exp_fields.at("target_points_mm").size(); ++i) {
      EXPECT_NEAR(got.fields.at("target_points_mm").at(i).at(0).get<double>(),
                  exp_fields.at("target_points_mm").at(i).at(0).get<double>(), kPidToleranceDeg);
      EXPECT_NEAR(got.fields.at("target_points_mm").at(i).at(1).get<double>(),
                  exp_fields.at("target_points_mm").at(i).at(1).get<double>(), kPidToleranceDeg);
    }
    return;
  }

  if (exp_topic == topics::variables_spec("ai") || exp_topic == topics::variables_spec("pid")) {
    ASSERT_EQ(got.fields.at("variables").size(), exp_fields.at("variables").size());
    for (const Json& exp_var : exp_fields.at("variables")) {
      const std::string name = exp_var.at("name").get<std::string>();
      const Json* got_var = find_variable(got.fields, name);
      ASSERT_NE(got_var, nullptr) << "missing variable " << name;
      EXPECT_EQ(got_var->at("value"), exp_var.at("value")) << "for variable " << name;
    }
  }
}

TEST(AutoControllerAppComparisonTest, MatchesPythonCoordinatorTrace) {
  std::ifstream input(fs::path(ONDOS_APP_GOLDEN_DIR) / "auto_controller_app_golden.json",
                      std::ios::binary);
  ASSERT_TRUE(input.good());
  const Json golden = Json::parse(input);

  const std::string model_version = golden.at("model_version").get<std::string>();
  AIController controller(fs::path(ONDOS_MODELS_DIR));
  controller.load(model_version);

  double fake_clock_s = 100.0;
  std::vector<PublishedEvent> emitted;

  AutoControllerApp::Options options;
  options.models_dir = fs::path(ONDOS_MODELS_DIR);
  options.load_default_model = false;
  options.initial_ai_controller = std::move(controller);

  AutoControllerApp app(
      [&emitted](std::string_view topic, const Json& fields) {
        emitted.push_back(PublishedEvent{std::string(topic), fields});
      },
      [&fake_clock_s]() { return fake_clock_s; },
      std::move(options));

  app.start();
  const Json& initial_exp = golden.at("initial_emitted");
  ASSERT_EQ(emitted.size(), initial_exp.size());
  for (std::size_t i = 0; i < initial_exp.size(); ++i) {
    check_emitted_event(emitted[i], initial_exp.at(i));
  }

  for (const Json& step : golden.at("steps")) {
    const std::string name = step.at("name").get<std::string>();
    SCOPED_TRACE(name);
    emitted.clear();
    fake_clock_s = step.at("at_s").get<double>();

    const std::string kind = step.at("kind").get<std::string>();
    if (kind == "msg") {
      dispatch_golden_message(app, step.at("topic").get<std::string>(), step.at("msg"));
    } else if (kind == "tick") {
      app.tick(fake_clock_s);
    } else {
      FAIL() << "unexpected golden step kind: " << kind;
    }

    const Json& exp_emitted = step.at("emitted");
    ASSERT_EQ(emitted.size(), exp_emitted.size());
    for (std::size_t i = 0; i < exp_emitted.size(); ++i) {
      check_emitted_event(emitted[i], exp_emitted.at(i));
    }
  }
}

}  // namespace
}  // namespace ondos::auto_controller::testing
