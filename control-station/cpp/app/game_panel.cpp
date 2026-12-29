#include "app/game_panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <utility>

#include "app/replayed.h"
#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/clock.h"
#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

using msg::Command;

// The game buttons in the order the panel shows them, in two groups: game, then maze and calibration. Set mode has
// its own row next to the mode choice.
const std::vector<std::vector<Command>>& command_rows() {
  static const std::vector<std::vector<Command>> rows{
      {Command::kStart, Command::kPause, Command::kResume, Command::kStop, Command::kNewGame, Command::kClearEStop},
      {Command::kReadMaze, Command::kCalibrateCamera, Command::kCalibrateGlove},
  };
  return rows;
}

// Every button of the panel, in the order the panel shows them.
std::vector<Command> panel_buttons() {
  std::vector<Command> buttons{Command::kSetMode};
  for (const std::vector<Command>& row : command_rows()) {
    buttons.insert(buttons.end(), row.begin(), row.end());
  }
  return buttons;
}

constexpr std::array<msg::Mode, 3> kModes{msg::Mode::kGlove, msg::Mode::kAi, msg::Mode::kSimple};
constexpr char kModeChoiceControl[] = "<select>";  // as the TypeScript app logged a choice list (E-T16)
constexpr char kModeChoiceId[] = "##mode";
// The buttons stand in columns of equal width, as many as fit (one column on a narrow panel), as in the prototype;
// two in the left column of the redesign.
constexpr float kMinButtonWidth = 150.0F;
constexpr ImVec2 kLogLineSpacing{10.0F, 4.0F};
// The log keeps room for this many lines; with less room left, the panel scrolls (review of #419).
constexpr float kLogMinLines = 5.0F;
constexpr char kLogChildId[] = "##log";

// Every bus message carries these (IF-03); the log leaves them out.
constexpr std::array<std::string_view, 4> kEnvelopeFields{"timestamp_s", "seq", "version", "writer"};

const char* button_label(Command cmd) {
  switch (cmd) {
    case Command::kSetMode:
      return "Set mode";
    case Command::kStart:
      return "Start";
    case Command::kPause:
      return "Pause";
    case Command::kResume:
      return "Resume";
    case Command::kStop:
      return "Stop";
    case Command::kNewGame:
      return "New game";
    case Command::kClearEStop:
      return "Clear E-stop";
    case Command::kReadMaze:
      return "Read maze";
    case Command::kCalibrateCamera:
      return "Calibrate camera";
    case Command::kCalibrateGlove:
      return "Calibrate glove";
    default:
      return "";  // the panel has no button for the other commands
  }
}

std::string format_number(double value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%g", value);
  return text;
}

// Local time of day, "HH:MM:SS".
std::string format_clock_time(double timestamp_s) {
  const auto time = static_cast<std::time_t>(timestamp_s);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &time);
#else
  localtime_r(&time, &local);
#endif
  char text[16];
  std::strftime(text, sizeof(text), "%H:%M:%S", &local);
  return text;
}

template <typename Message>
std::optional<Message> read_message(const Json& msg) {
  CheckLog log;
  return parse_message<Message>(msg, log);
}

std::string format_warning(const msg::GameWarning& warning) {
  return std::string(msg::to_string(warning.kind)) + " " + format_number(warning.intensity_pct) + "%";
}

std::string format_wall_hit(const msg::VisionEvent& event) {
  std::string text = "wall hit";
  if (event.wall_side) {
    text += " " + std::string(msg::to_string(*event.wall_side));
  }
  text += ", cell " + std::to_string(event.cell.row) + "," + std::to_string(event.cell.col);
  if (event.impact_speed_mm_s) {
    text += ", " + format_number(*event.impact_speed_mm_s) + " mm/s";
  }
  return text;
}

// Every field except the envelope, for a topic without its own summary.
std::string format_fields(const Json& msg) {
  Json fields = msg;
  for (const std::string_view field : kEnvelopeFields) {
    fields.erase(std::string(field));
  }
  return fields.dump();
}

// The short text after the topic in a log line.
std::string format_log_summary(std::string_view topic, const Json& msg) {
  if (topic == topics::kGameWarning) {
    if (const auto warning = read_message<msg::GameWarning>(msg)) {
      return format_warning(*warning);
    }
  }
  if (topic == topics::kVisionEvent) {
    if (const auto event = read_message<msg::VisionEvent>(msg)) {
      return format_wall_hit(*event);
    }
  }
  return format_fields(msg);
}

// How many command buttons stand side by side in this width.
int command_columns(float width) {
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  return std::max(1, static_cast<int>((width + spacing) / (theme::scaled(kMinButtonWidth) + spacing)));
}

double message_time_s(const Json& msg) {
  const auto timestamp = msg.find("timestamp_s");
  return timestamp != msg.end() && timestamp->is_number() ? timestamp->get<double>() : now_s();
}

}  // namespace

GamePanel::GamePanel(Bus& bus, CommandSender& sender, UiLog& ui_log) : bus_(bus), sender_(sender), ui_log_(ui_log) {
  // Grey until game/state arrives.
  update_buttons(std::nullopt);

  subscriptions_.push_back(bus.subscribe<msg::GameState>([this](const Delivered<msg::GameState>& m) {
    last_known_state_ = m.message.state;
    update_buttons(m.message.state);
  }));
  subscriptions_.push_back(bus.subscribe<msg::VisionMaze>([this](const Delivered<msg::VisionMaze>& m) {
    maze_id_ = m.message.maze_id;
    update_buttons(current_state_);
  }));
  subscriptions_.push_back(bus.subscribe<msg::PlanRoute>([this](const Delivered<msg::PlanRoute>& m) {
    route_ = m.message;
    update_buttons(current_state_);
  }));

  const auto log_message = [this](const ReceivedMessage& received) { add_log(received.topic, received.message); };
  subscriptions_.push_back(bus.subscribe(std::string(topics::kGameWarning), log_message, ReplayMessages::Accept));
  subscriptions_.push_back(bus.subscribe(std::string(topics::kVisionEvent), log_message, ReplayMessages::Accept));
}

GamePanel::~GamePanel() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

std::optional<std::string> GamePanel::send_command(msg::CsCommand command) {
  last_command_ = command.cmd;
  last_request_id_ = sender_.send_command(std::move(command));
  return last_request_id_;
}

void GamePanel::start_replay(const std::string& file, double speed) {
  msg::CsCommand command;
  command.cmd = Command::kReplay;
  command.file = file;
  command.speed = speed;
  send_command(std::move(command));
}

void GamePanel::update_buttons(std::optional<msg::State> state) {
  current_state_ = state;
  enabled_.clear();
  if (state) {
    for (const Command cmd : panel_buttons()) {
      const bool is_allowed = is_command_allowed(cmd, *state);
      if (is_allowed && (cmd != Command::kResume || has_valid_route())) {
        enabled_.push_back(cmd);
      }
    }
  }
  std::vector<std::string> enabled_names;
  for (const Command cmd : enabled_) {
    enabled_names.emplace_back(msg::to_string(cmd));
  }
  ui_log_.log_buttons(ButtonPanel::kGamePanel, enabled_names);  // test E-T2
}

void GamePanel::add_log(std::string_view topic, const Json& msg) {
  const std::string replay_mark = is_replayed(msg) ? "[replay] " : "";
  log_lines_.push_front("[" + format_clock_time(message_time_s(msg)) + "] " + replay_mark + std::string(topic) +
                        ": " + format_log_summary(topic, msg));
  while (log_lines_.size() > kDefaultLogMaxLines) {
    log_lines_.pop_back();
  }
}

void GamePanel::draw() {
  draw_mode_row();
  bool is_first_group = true;
  for (const std::vector<Command>& group : command_rows()) {
    if (!is_first_group) {
      ImGui::Separator();  // the game buttons, then the maze and calibration buttons
    }
    is_first_group = false;
    draw_command_grid(group);
  }
  const std::string status = last_command_status();
  if (!status.empty()) {
    ImGui::PushTextWrapPos(0.0F);  // a long reply wraps at the panel's edge
    ImGui::TextDisabled("%s", status.c_str());
    ImGui::PopTextWrapPos();
  }
}

float GamePanel::content_height(float width) const {
  const ImGuiStyle& style = ImGui::GetStyle();
  const float button_height = action_button_height();
  const int columns = command_columns(width);
  float height = std::max(ImGui::GetFrameHeight(), button_height);  // the mode row
  for (const std::vector<Command>& group : command_rows()) {
    const int rows = (static_cast<int>(group.size()) + columns - 1) / columns;
    height += static_cast<float>(rows) * (style.ItemSpacing.y + button_height);
  }
  height += static_cast<float>(command_rows().size() - 1) * (style.ItemSpacing.y + style.SeparatorSize);
  // The last command's status, wrapped as draw() wraps it; room for one line is kept while there is none.
  const float status_height = ImGui::CalcTextSize(last_command_status().c_str(), nullptr, false, width).y;
  return height + style.ItemSpacing.y + std::max(ImGui::GetTextLineHeight(), status_height);
}

std::vector<std::string> GamePanel::controls() const {
  std::vector<std::string> shown{kModeChoiceControl};
  for (const Command cmd : panel_buttons()) {
    shown.emplace_back(button_label(cmd));
  }
  return shown;
}

const std::vector<Command>& GamePanel::enabled_commands() const { return enabled_; }

std::string GamePanel::last_command_status() const {
  return last_command_ ? sender_.command_status(*last_command_, last_request_id_) : std::string();
}

const std::deque<std::string>& GamePanel::log_lines() const { return log_lines_; }

bool GamePanel::has_valid_route() const {
  return route_ && route_->status == msg::RouteStatus::kValid && route_->maze_id == maze_id_;
}

bool GamePanel::is_enabled(Command cmd) const {
  return std::find(enabled_.begin(), enabled_.end(), cmd) != enabled_.end();
}

void GamePanel::draw_mode_row() {
  // The list takes the row's width beside the Set mode button.
  const float button_width = action_button_width(button_label(Command::kSetMode));
  ImGui::BeginDisabled(!is_enabled(Command::kSetMode));
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - button_width - ImGui::GetStyle().ItemSpacing.x);
  if (ImGui::BeginCombo(kModeChoiceId, mode_label(selected_mode_))) {
    for (const msg::Mode mode : kModes) {
      if (ImGui::Selectable(mode_label(mode), mode == selected_mode_)) {
        selected_mode_ = mode;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (draw_command_button(Command::kSetMode, button_width)) {
    msg::CsCommand command;
    command.cmd = Command::kSetMode;
    command.mode = selected_mode_;
    send_command(std::move(command));
  }
}

void GamePanel::draw_command_grid(const std::vector<Command>& commands) {
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float available = ImGui::GetContentRegionAvail().x;
  const int columns = command_columns(available);
  const float width =
      std::floor((available - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns));
  int column = 0;
  for (const Command cmd : commands) {
    if (column != 0) {
      ImGui::SameLine();
    }
    column = (column + 1) % columns;
    if (draw_command_button(cmd, width)) {
      msg::CsCommand command;
      command.cmd = cmd;
      send_command(std::move(command));
    }
  }
}

bool GamePanel::draw_command_button(Command cmd, float width) {
  const bool is_pressed = action_button(button_label(cmd), ImVec2(width, 0.0F), is_enabled(cmd));
  if (is_pressed) {
    ui_log_.log_click(msg::to_string(cmd));  // test E-T3: the click time, before the command is sent
  }
  return is_pressed;
}

void GamePanel::draw_log() const {
  const theme::FontScope mono(theme::fonts().mono, theme::kLogSize);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, theme::scaled(kLogLineSpacing));
  const float min_height = ImGui::GetTextLineHeightWithSpacing() * kLogMinLines;
  if (ImGui::BeginChild(kLogChildId, ImVec2(0.0F, std::max(ImGui::GetContentRegionAvail().y, min_height)))) {
    ImGui::PushTextWrapPos(0.0F);  // a long line wraps at the panel's edge
    for (const std::string& log_line : log_lines_) {
      ImGui::TextUnformatted(log_line.c_str());
    }
    ImGui::PopTextWrapPos();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

}  // namespace ondos::control_station
