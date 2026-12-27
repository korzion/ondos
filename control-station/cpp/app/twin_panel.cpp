#include "app/twin_panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

#include "app/maze_scene.h"
#include "app/theme.h"
#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/message.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerS = 1000.0;
constexpr double kStatsPeriodMs = 1000.0;  // the FPS and delay shown are over the last second
constexpr double kPi = 3.14159265358979323846;

constexpr char kNoMazeText[] = "No maze";
constexpr char kStaleText[] = "Stale data:";
constexpr char kPredictedText[] = "Ball position predicted";
constexpr char kLostText[] = "Ball not visible";
constexpr char kStatsHiddenText[] = "FPS";
constexpr char kResetViewText[] = "Reset view";
constexpr char kViewId[] = "##twin_view";
constexpr char kStatsId[] = "##twin_stats";
constexpr float kOverlayMarginPx = 8.0F;
constexpr std::size_t kNumberTextSize = 128;

bool is_older_than(const std::optional<double>& t_recv_s, double now_s, double max_age_ms) {
  return !t_recv_s || (now_s - *t_recv_s) * kMsPerS > max_age_ms;
}

// JavaScript's toFixed(0) of a value that is not negative: the nearest whole number, a tie away from zero.
std::string whole_number_text(double value) { return std::to_string(std::lround(value)); }

double number_or(const Json& msg, const char* field, double fallback) {
  const auto value = msg.find(field);
  return value != msg.end() && value->is_number() ? value->get<double>() : fallback;
}

}  // namespace

TwinClocks system_twin_clocks() {
  return TwinClocks{[] { return now_s(); },
                    [] {
                      return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch())
                          .count();
                    }};
}

TwinPanel::TwinPanel(Bus& bus, TestLog twin_log, TwinClocks clocks)
    : bus_(bus), twin_log_(std::move(twin_log)), clocks_(std::move(clocks)) {}

TwinPanel::~TwinPanel() { on_close(); }

// ------------------------------------------------------------------ E.5 methods

void TwinPanel::set_maze(const Json& message) {
  CheckLog log;
  const std::optional<msg::VisionMaze> vision_maze = parse_message<msg::VisionMaze>(message, log);
  if (!vision_maze) {
    return;  // the bus has checked the message already; a maze the struct cannot read changes nothing
  }
  // A maze that cannot be drawn (walls of another size than rows x cols, a target outside it) keeps the old one, as
  // the TypeScript Twin did; read_maze checks it as MazeView does.
  const std::optional<MazeGrid> maze = read_maze(*vision_maze);
  if (!maze) {
    return;
  }
  scene_.set_maze(*maze, vision_maze->target_cell);
  has_maze_ = true;  // only once the maze is built
}

void TwinPanel::update(const TwinFrame& frame) { scene_.update(frame); }

void TwinPanel::set_stale(bool is_stale) { scene_.set_stale(is_stale); }

// ------------------------------------------------------------------ open and close

void TwinPanel::on_open() {
  if (!subscriptions_.empty()) {
    return;
  }
  // E-T9: the twin shows a replayed game, so replayed messages are taken too.
  for (const std::string_view topic : {topics::kVisionMaze, topics::kVisionBall, topics::kPlatformState,
                                       topics::kAiStatus}) {
    subscriptions_.push_back(bus_.subscribe(
        std::string(topic), [this](const ReceivedMessage& received) { on_message(received); },
        ReplayMessages::Accept));
  }
  undrawn_sent_s_.clear();
  start_stats_period(clocks_.bus_now_s());
}

void TwinPanel::on_close() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
  subscriptions_.clear();
}

void TwinPanel::on_hidden() {
  undrawn_sent_s_.clear();
  start_stats_period(clocks_.bus_now_s());
}

bool TwinPanel::is_subscribed() const { return !subscriptions_.empty(); }

void TwinPanel::on_message(const ReceivedMessage& received) {
  if (received.topic == topics::kVisionMaze) {
    set_maze(received.message);
  } else if (received.topic == topics::kVisionBall) {
    ball_ = receive(received);
  } else if (received.topic == topics::kPlatformState) {
    platform_ = receive(received);
  } else if (received.topic == topics::kAiStatus) {
    ai_status_ = receive(received);
  }
}

std::optional<TwinPanel::LatestMessage> TwinPanel::receive(const ReceivedMessage& received) {
  // A message without a valid timestamp_s is still drawn, but it has no delay.
  const auto sent_s = received.message.find("timestamp_s");
  if (sent_s != received.message.end() && sent_s->is_number() && std::isfinite(sent_s->get<double>())) {
    undrawn_sent_s_.push_back(sent_s->get<double>());
  }
  return LatestMessage{received.message, received.t_recv_s};
}

// ------------------------------------------------------------------ one frame

void TwinPanel::run_frame(const std::function<void()>& draw_view) {
  const double now_s = clocks_.bus_now_s();
  const std::vector<std::string_view> stale = stale_topics(now_s);
  set_stale(!stale.empty());
  const TwinFrame frame = build_frame(now_s, stale);
  built_frame_ = frame;
  update(frame);
  show_status(stale, frame.ball_look);
  if (draw_view) {
    draw_view();
  }
  end_frame(clocks_.bus_now_s());
  count_frame(now_s);
}

std::optional<double> TwinPanel::t_recv_of(const std::optional<LatestMessage>& latest) {
  return latest ? std::optional<double>(latest->t_recv_s) : std::nullopt;
}

// A topic is stale when it never came or came longer ago than its limit.
std::vector<std::string_view> TwinPanel::stale_topics(double now_s) const {
  std::vector<std::string_view> stale;
  if (is_older_than(t_recv_of(ball_), now_s, kTwinBallMaxAgeMs)) {
    stale.push_back(topics::kVisionBall);
  }
  if (is_older_than(t_recv_of(platform_), now_s, kTwinPlatformMaxAgeMs)) {
    stale.push_back(topics::kPlatformState);
  }
  return stale;
}

// Without a maze there is no plate to put the ball and the AI points on, and the ball's size is not known.
TwinFrame TwinPanel::build_frame(double now_s, const std::vector<std::string_view>& stale) const {
  TwinFrame frame;
  if (has_maze_ && ball_) {
    frame.ball_mm = BoardPoint{number_or(ball_->msg, "x_mm", 0.0), number_or(ball_->msg, "y_mm", 0.0)};
  }
  frame.ball_look = ball_look(std::find(stale.begin(), stale.end(), topics::kVisionBall) != stale.end());
  if (platform_) {
    frame.tilt_x_deg = number_or(platform_->msg, "tilt_x_deg", 0.0);
    frame.tilt_y_deg = number_or(platform_->msg, "tilt_y_deg", 0.0);
  }
  const bool is_ai_fresh = !is_older_than(t_recv_of(ai_status_), now_s, kTwinAiStatusMaxAgeMs);
  if (has_maze_ && is_ai_fresh) {
    CheckLog log;
    if (const std::optional<msg::AiStatusMessage> ai = parse_message<msg::AiStatusMessage>(ai_status_->msg, log)) {
      frame.target_points_mm = ai->target_points_mm;
    }
  }
  return frame;
}

// The most important look wins: stale > lost > predicted > normal.
BallLook TwinPanel::ball_look(bool is_ball_stale) const {
  if (is_ball_stale || !ball_) {
    return BallLook::kStale;
  }
  if (!ball_->msg.value("is_visible", false)) {
    return BallLook::kLost;
  }
  if (ball_->msg.value("is_predicted", false)) {
    return BallLook::kPredicted;
  }
  return BallLook::kNormal;
}

void TwinPanel::show_status(const std::vector<std::string_view>& stale, BallLook look) {
  std::vector<std::string> lines;
  if (!has_maze_) {
    lines.emplace_back(kNoMazeText);
  }
  if (!stale.empty()) {
    std::string line = kStaleText;
    for (std::size_t i = 0; i < stale.size(); ++i) {
      line += (i == 0 ? " " : ", ") + std::string(stale[i]);
    }
    lines.push_back(line);
  } else if (look == BallLook::kPredicted) {
    lines.emplace_back(kPredictedText);
  } else if (look == BallLook::kLost) {
    lines.emplace_back(kLostText);
  }
  status_text_.clear();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    status_text_ += (i == 0 ? "" : "\n") + lines[i];
  }
}

// ASSUMPTION (agreed in #101): E-R6 "from message to screen" is the time from a message's envelope timestamp_s to the
// end of the frame that first draws it. Every message counts, not only the latest one per frame. Called right after
// the frame is drawn: the corner shows the largest delay, and the E-T14 log gets the send times, so the test computes
// the delays itself. ImGui puts the frame on the screen a moment later, in the same tick of the loop, as the browser
// did after render().
void TwinPanel::end_frame(double drawn_s) {
  std::vector<double> sent_s;
  sent_s.swap(undrawn_sent_s_);
  for (const double s : sent_s) {
    largest_delay_ms_ = std::max(largest_delay_ms_, (drawn_s - s) * kMsPerS);
  }
  if (twin_log_.is_on()) {
    twin_log_.write_line(Json{{"t_s", clocks_.wall_now_s()}, {"drawn_s", drawn_s}, {"sent_s", sent_s}});
  }
}

void TwinPanel::count_frame(double now_s) {
  ++frames_in_period_;
  const double period_ms = (now_s - period_start_s_) * kMsPerS;
  if (period_ms < kStatsPeriodMs) {
    return;
  }
  if (is_stats_shown_) {
    const double fps = frames_in_period_ * kMsPerS / period_ms;
    stats_text_ = whole_number_text(fps) + " FPS \xc2\xb7 " + whole_number_text(largest_delay_ms_) + " ms";
  } else {
    stats_text_ = kStatsHiddenText;
  }
  start_stats_period(now_s);
}

void TwinPanel::start_stats_period(double now_s) {
  frames_in_period_ = 0;
  largest_delay_ms_ = 0.0;
  period_start_s_ = now_s;
}

void TwinPanel::toggle_stats() {
  is_stats_shown_ = !is_stats_shown_;
  if (!is_stats_shown_) {
    stats_text_ = kStatsHiddenText;
  }
}

void TwinPanel::log_display(double display_hz) {
  if (twin_log_.is_on()) {
    twin_log_.write_line(Json{{"t_s", clocks_.wall_now_s()}, {"display_hz", display_hz}});
  }
}

// PORTING.md section 9: the ball position and the plate tilt per axis as plain numbers, as the view shows them.
// roll = tilt_x_deg and pitch = tilt_y_deg, the names IF-01 gives the hand tilt that drives them.
std::string TwinPanel::numbers_text() const {
  const TwinFrame& shown = scene_.shown();
  std::array<char, kNumberTextSize> text{};
  if (shown.ball_mm) {
    std::snprintf(text.data(), text.size(), "Ball x %.1f mm, y %.1f mm   Tilt roll %.1f\xc2\xb0, pitch %.1f\xc2\xb0",
                  shown.ball_mm->x_mm, shown.ball_mm->y_mm, shown.tilt_x_deg, shown.tilt_y_deg);
  } else {
    std::snprintf(text.data(), text.size(), "Ball x -, y -   Tilt roll %.1f\xc2\xb0, pitch %.1f\xc2\xb0",
                  shown.tilt_x_deg, shown.tilt_y_deg);
  }
  return std::string(text.data());
}

// ------------------------------------------------------------------ drawing

void TwinPanel::draw() {
  run_frame([this] {
    ImGui::TextUnformatted(numbers_text().c_str());
    const ImVec2 view_min = ImGui::GetCursorScreenPos();
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const ImVec2 view_size{std::max(available.x, 1.0F), std::max(available.y, 1.0F)};
    // The view takes the mouse for turning and zooming; the buttons over it are allowed to overlap it.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton(kViewId, view_size);
    handle_mouse(view_size);
    scene_.draw(*ImGui::GetWindowDrawList(), view_min, view_size);
    draw_overlays(view_min, view_size);
  });
}

// OrbitControls of the TypeScript view: a drag turns the camera (a drag across the view's height turns it once
// around), the wheel moves it nearer or farther; no panning.
void TwinPanel::handle_mouse(ImVec2 view_size) {
  const ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0F)) {
    const double turn_per_px = 2.0 * kPi / static_cast<double>(view_size.y);
    turn_camera(scene_.camera(), -turn_per_px * io.MouseDelta.x, -turn_per_px * io.MouseDelta.y);
  }
  if (ImGui::IsItemHovered() && io.MouseWheel != 0.0F) {
    zoom_camera(scene_.camera(), io.MouseWheel);
  }
}

void TwinPanel::draw_overlays(ImVec2 view_min, ImVec2 view_size) {
  ImDrawList& draw_list = *ImGui::GetWindowDrawList();
  // Light text on the dark view (#424 review: dark text could not be read there).
  const ImU32 text_colour = ImGui::GetColorU32(theme::kTwinText);
  const ImVec2 button_size = ImGui::CalcTextSize(kResetViewText);
  const ImGuiStyle& style = ImGui::GetStyle();
  const float button_width = button_size.x + 2.0F * style.FramePadding.x;
  if (!status_text_.empty()) {
    // Wrapped left of "Reset view", so the warning is never under the button (IF-02: a visible stale warning).
    const float wrap_width = std::max(view_size.x - button_width - 3.0F * theme::scaled(kOverlayMarginPx), 1.0F);
    draw_list.AddText(
        nullptr, 0.0F,
        ImVec2{view_min.x + theme::scaled(kOverlayMarginPx), view_min.y + theme::scaled(kOverlayMarginPx)}, text_colour,
        status_text_.c_str(), nullptr, wrap_width);
  }
  // "Reset view" in the top right corner.
  ImGui::SetCursorScreenPos(ImVec2{view_min.x + view_size.x - button_width - theme::scaled(kOverlayMarginPx),
                                   view_min.y + theme::scaled(kOverlayMarginPx)});
  ImGui::PushStyleColor(ImGuiCol_Text, theme::kOnButton);
  if (ImGui::Button(kResetViewText)) {
    scene_.reset_view();
  }
  ImGui::PopStyleColor();
  // The FPS and delay in the bottom right corner; a click shows or hides them.
  if (!stats_text_.empty()) {
    const ImVec2 stats_size = ImGui::CalcTextSize(stats_text_.c_str());
    const ImVec2 stats_min{view_min.x + view_size.x - stats_size.x - theme::scaled(kOverlayMarginPx),
                           view_min.y + view_size.y - stats_size.y - theme::scaled(kOverlayMarginPx)};
    ImGui::SetCursorScreenPos(stats_min);
    if (ImGui::InvisibleButton(kStatsId, stats_size)) {
      toggle_stats();
    }
    draw_list.AddText(stats_min, text_colour, stats_text_.c_str());
  }
}

}  // namespace ondos::control_station
