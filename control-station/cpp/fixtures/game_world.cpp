#include "fixtures/game_world.h"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "fixtures/timer_period.h"
#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr double kEditStatePeriodS = 1.0;  // IF-04: vision/edit_state on every change + 1 Hz
// The loop's timer adds its period to a Unix time near 1.8e9 s, where a double has steps of about 2e-7 s, so 25
// ticks of 40 ms can add up to a hair under one second. Without this margin the 1 Hz edit state would sometimes wait
// one frame longer.
constexpr double kClockStepToleranceS = 1e-3;
constexpr const char* kValidRoute = "valid";
constexpr const char* kInvalidRoute = "invalid";

constexpr std::string_view kWorldTopics[] = {topics::kVisionBall,      topics::kVisionMaze,
                                            topics::kPlanDistanceMap, topics::kPlanRoute,
                                            topics::kVisionEditState, topics::kPlatformState,
                                            topics::kGloveState};

Json checked_examples(Json examples) {
  for (const std::string_view topic : kWorldTopics) {
    if (!examples.contains(std::string(topic))) {
      throw std::invalid_argument("GameWorld needs an example message of " + std::string(topic));
    }
  }
  return examples;
}

// A typo in a fixture file fails here, at the line that caused it, instead of adding a field nobody reads or a value
// that throws later inside the timer (#393 review).
void check_changes(const Json& fields, const Json& changes) {
  if (!changes.is_object()) {
    throw std::invalid_argument("GameWorld::change needs a JSON object, got " + changes.dump());
  }
  for (const auto& item : changes.items()) {
    if (!fields.contains(item.key())) {
      throw std::invalid_argument("unknown world field: " + item.key());
    }
    if (item.value().type() != fields.at(item.key()).type()) {
      throw std::invalid_argument("world field " + item.key() + " needs a " + fields.at(item.key()).type_name() +
                                  ", got " + item.value().dump());
    }
  }
}

// A distance without is_distance_given would be ignored, so a test could pass for the wrong reason (#393 review).
void check_ball_frame(const BallFrame& frame) {
  if (frame.distance_to_exit_cells && !frame.is_distance_given) {
    throw std::invalid_argument("BallFrame has distance_to_exit_cells but is_distance_given is false");
  }
}

// a with the fields of b on top (Python's {**a, **b}).
Json merged(Json a, const Json& b) {
  a.update(b);
  return a;
}

}  // namespace

Json healthy_world() {
  return Json{{"maze_id", "demo"},
              {"edit_state", "clear"},
              {"is_edit_state_publishing", true},
              {"is_ball_publishing", true},
              {"is_ball_visible", true},
              {"route_status", kValidRoute},
              {"is_glove_connected", true},
              {"is_platform_publishing", true},
              {"is_e_stop", false},
              {"fault", "none"}};
}

GameWorld::GameWorld(EventLoop& loop, const BusOptions& options, Json examples, double rate_hz)
    : loop_(loop),
      period_ms_(period_from_rate(rate_hz, "GameWorld")),
      vision_(loop, std::string(msg::to_string(msg::Writer::kVision)), options),
      bridge_(loop, std::string(msg::to_string(msg::Writer::kBridge)), options),
      examples_(checked_examples(std::move(examples))),
      fields_(healthy_world()) {}

GameWorld::~GameWorld() { close(); }

void GameWorld::start() {
  if (timer_) {
    return;
  }
  vision_.connect();
  bridge_.connect();
  // Retained topics: the bus keeps them until the broker answers, then sends them.
  publish_scan();
  timer_ = loop_.call_every(period_ms_, [this] { publish_frame(); });
}

// A second call (E-T15 closes the world mid-game, the test closes it again at the end) finds no timer, and
// Bus::close() does nothing for a bus that is already closed.
void GameWorld::close() {
  if (timer_) {
    loop_.cancel(*timer_);
    timer_.reset();
  }
  vision_.close();
  bridge_.close();
}

void GameWorld::change(const Json& changes) {
  check_changes(fields_, changes);
  const bool is_new_maze = changes.value("maze_id", fields_.at("maze_id")) != fields_.at("maze_id");
  fields_.update(changes);
  if (is_new_maze) {
    publish_scan();
  }
  if (changes.contains("edit_state") || changes.contains("is_edit_state_publishing")) {
    publish_edit_state();
  }
}

void GameWorld::reset() { change(healthy_world()); }

void GameWorld::publish_scan() {
  const Json maze_id = {{"maze_id", fields_.at("maze_id")}};
  vision_.publish(topics::kVisionMaze, merged(example(topics::kVisionMaze), maze_id));
  vision_.publish(topics::kPlanDistanceMap, merged(example(topics::kPlanDistanceMap), maze_id));
}

void GameWorld::publish_ball_frame(const BallFrame& frame) {
  check_ball_frame(frame);
  Json ball_changes = {{"is_on_exit", frame.is_on_exit}};
  if (frame.position_mm) {
    ball_changes["x_mm"] = frame.position_mm->x_mm;
    ball_changes["y_mm"] = frame.position_mm->y_mm;
  }
  if (frame.is_visible) {
    ball_changes["is_visible"] = *frame.is_visible;
  }
  Json route_changes = Json::object();
  if (frame.is_distance_given) {
    route_changes["distance_to_exit_cells"] =
        frame.distance_to_exit_cells ? Json(*frame.distance_to_exit_cells) : Json(nullptr);
  }
  publish_ball(ball_changes, route_changes);
}

void GameWorld::publish_frame() {
  // Python's connect() waits for the broker before the first frame. Here connecting runs in the loop, so a tick
  // before both connections are up sends nothing, and seq starts at 0 as in Python.
  if (!vision_.is_connected() || !bridge_.is_connected()) {
    return;
  }
  if (is_on("is_ball_publishing")) {
    publish_ball(Json{{"is_on_exit", false}}, Json::object());
  }
  bridge_.publish(topics::kGloveState,
                  merged(example(topics::kGloveState), {{"is_connected", fields_.at("is_glove_connected")}}));
  if (is_on("is_platform_publishing")) {
    bridge_.publish(topics::kPlatformState, merged(example(topics::kPlatformState),
                                                   {{"is_e_stop", fields_.at("is_e_stop")},
                                                    {"fault", fields_.at("fault")}}));
  }
  if (is_edit_state_due()) {
    publish_edit_state();
  }
}

void GameWorld::publish_ball(const Json& ball_changes, const Json& route_changes) {
  // Vision sends plan/route for each vision/ball, so both stop together.
  Json ball = merged(merged(example(topics::kVisionBall), {{"is_visible", fields_.at("is_ball_visible")}}),
                     ball_changes);
  std::string route_status = fields_.at("route_status");
  Json given_route = route_changes;
  if (!ball.at("is_visible").get<bool>()) {
    // IF-04: while the ball is not visible its velocity is 0 and the route is invalid.
    ball["vx_mm_s"] = 0.0;
    ball["vy_mm_s"] = 0.0;
    route_status = kInvalidRoute;
    given_route = Json::object();
  }
  const Json sent_ball = vision_.publish(topics::kVisionBall, std::move(ball));
  vision_.publish(topics::kPlanRoute, merged(route(route_status, sent_ball.at("seq")), given_route));
}

// The example route for the current maze; without a valid route there are no points (IF-04).
Json GameWorld::route(const std::string& route_status, const Json& ball_seq) const {
  Json route = merged(example(topics::kPlanRoute),
                      {{"maze_id", fields_.at("maze_id")}, {"ball_seq", ball_seq}, {"status", route_status}});
  if (route_status != kValidRoute) {
    route["target_points_mm"] = Json::array();
    route["distance_to_exit_cells"] = nullptr;
  }
  return route;
}

void GameWorld::publish_edit_state() {
  if (!is_on("is_edit_state_publishing")) {
    return;
  }
  last_edit_state_s_ = now_s();
  vision_.publish(topics::kVisionEditState, merged(example(topics::kVisionEditState),
                                                   {{"state", fields_.at("edit_state")},
                                                    {"maze_id", fields_.at("maze_id")}}));
}

bool GameWorld::is_edit_state_due() const {
  return !last_edit_state_s_ || now_s() - *last_edit_state_s_ >= kEditStatePeriodS - kClockStepToleranceS;
}

bool GameWorld::is_on(std::string_view field) const { return fields_.at(std::string(field)).get<bool>(); }

const Json& GameWorld::example(std::string_view topic) const { return examples_.at(std::string(topic)); }

}  // namespace ondos::control_station
