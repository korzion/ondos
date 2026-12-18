#include "app/game_panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <utility>

#include "ondos/clock.h"
#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

using msg::Command;

// The game buttons in the order the panel shows them, one row each: game, then maze and calibration. Set mode has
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
constexpr float kModeChoiceWidthEm = 8.0F;  // room for the longest mode name and the arrow
constexpr char kLogTitle[] = "Log";
constexpr char kLogChildId[] = "##log";

// Every bus message carries these (IF-03); the log leaves them out.
constexpr std::array<std::string_view, 4> kEnvelopeFields{"timestamp_s", "seq", "version", "writer"};
constexpr std::string_view kReplayWriter = "replay";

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

double message_time_s(const Json& msg) {
  const auto timestamp = msg.find("timestamp_s");
  return timestamp != msg.end() && timestamp->is_number() ? timestamp->get<double>() : now_s();
}

bool is_replayed(const Json& msg) {
  const auto writer = msg.find("writer");
  return writer != msg.end() && writer->is_string() && writer->get<std::string>() == kReplayWriter;
}

}  // namespace

GamePanel::GamePanel(Bus& bus, CommandSender& sender, UiLog& ui_log) : bus_(bus), sender_(sender), ui_log_(ui_log) {
  // Grey until game/state arrives.
  update_buttons(std::nullopt);

  subscriptions_.push_back(
      bus.subscribe<msg::GameState>([this](const Delivered<msg::GameState>& m) { update_buttons(m.message.state); }));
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

void GamePanel::send_command(msg::CsCommand command) {
  last_command_ = command.cmd;
  last_request_id_ = sender_.send_command(std::move(command));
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
  for (const std::vector<Command>& row : command_rows()) {
    draw_command_row(row);
  }
  const std::string status = last_command_status();
  if (!status.empty()) {
    ImGui::TextUnformatted(status.c_str());
  }
  ImGui::Separator();
  draw_log();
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
  if (!last_command_) {
    return {};
  }
  const std::string cmd(msg::to_string(*last_command_));
  if (!last_request_id_) {
    return cmd + ": not sent, bus not connected";
  }
  const TrackedRequest* request = sender_.tracker().find(*last_request_id_);
  return request == nullptr ? std::string() : cmd + ": " + describe(*request);
}

const std::deque<std::string>& GamePanel::log_lines() const { return log_lines_; }

bool GamePanel::has_valid_route() const {
  return route_ && route_->status == msg::RouteStatus::kValid && route_->maze_id == maze_id_;
}

bool GamePanel::is_enabled(Command cmd) const {
  return std::find(enabled_.begin(), enabled_.end(), cmd) != enabled_.end();
}

void GamePanel::draw_mode_row() {
  ImGui::BeginDisabled(!is_enabled(Command::kSetMode));
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * kModeChoiceWidthEm);
  if (ImGui::BeginCombo(kModeChoiceId, std::string(msg::to_string(selected_mode_)).c_str())) {
    for (const msg::Mode mode : kModes) {
      if (ImGui::Selectable(std::string(msg::to_string(mode)).c_str(), mode == selected_mode_)) {
        selected_mode_ = mode;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (draw_command_button(Command::kSetMode)) {
    msg::CsCommand command;
    command.cmd = Command::kSetMode;
    command.mode = selected_mode_;
    send_command(std::move(command));
  }
}

void GamePanel::draw_command_row(const std::vector<Command>& commands) {
  bool is_first = true;
  for (const Command cmd : commands) {
    if (!is_first) {
      ImGui::SameLine();
    }
    is_first = false;
    if (draw_command_button(cmd)) {
      msg::CsCommand command;
      command.cmd = cmd;
      send_command(std::move(command));
    }
  }
}

bool GamePanel::draw_command_button(Command cmd) {
  ImGui::BeginDisabled(!is_enabled(cmd));
  const bool is_pressed = ImGui::Button(button_label(cmd));
  ImGui::EndDisabled();
  if (is_pressed) {
    ui_log_.log_click(msg::to_string(cmd));  // test E-T3: the click time, before the command is sent
  }
  return is_pressed;
}

void GamePanel::draw_log() const {
  ImGui::TextUnformatted(kLogTitle);
  if (ImGui::BeginChild(kLogChildId)) {
    for (const std::string& log_line : log_lines_) {
      ImGui::TextUnformatted(log_line.c_str());
    }
  }
  ImGui::EndChild();
}

}  // namespace ondos::control_station
