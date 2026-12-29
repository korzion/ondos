#include "app/replay_controller.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <system_error>
#include <utility>

#include "app/replayed.h"
#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

// If the tool is not online this long after Play, it is not running or refused the command; the panel then gives up
// instead of waiting for ever.
constexpr std::chrono::milliseconds kStartTimeout{5000};
// One part takes a few milliseconds, so the frames and the E-stop go on while a long recording is read.
constexpr std::size_t kLinesPerPart = 200;
constexpr double kMsPerS = 1000.0;
constexpr std::chrono::milliseconds kReplyTimeout{constants::kCommandReplyTimeoutMs};
// From accepted to done: the tool reads the file up to the position, about 0.1 s per MB.
constexpr std::chrono::milliseconds kSeekTimeout{30000};

constexpr char kNoFileText[] = "No recording selected";
constexpr char kNoRecordingsText[] = "No recordings yet";
constexpr char kWaitingText[] = "Waiting for the replay tool";
constexpr char kNotStartedText[] = "The replay tool did not start: is it running?";
constexpr char kToolBusyText[] = "The replay tool is still playing a replay (Stop ends it)";
constexpr char kBusNotConnectedText[] = "Bus not connected: the replay cannot start";
constexpr char kBusLostText[] = "Bus not connected: the replay ended here";
constexpr char kNoSeekReplyText[] = "The replay tool did not answer: the position did not change";
constexpr char kSeekNotDoneText[] = "The replay tool did not reach the position: press Stop and play again";
constexpr char kNoGameStateText[] = "Recorded game: no game state yet";

constexpr char kChoiceControl[] = "<select>";  // as the TypeScript app logged a choice list (E-T16)
constexpr char kPlayLabel[] = "Play";
constexpr char kPauseLabel[] = "Pause";
constexpr char kStopLabel[] = "Stop";
constexpr char kTimelineControl[] = "<timeline>";
constexpr char kTimelineId[] = "##timeline";
constexpr char kFileChoiceId[] = "##file";
constexpr char kSpeedChoiceId[] = "##speed";
constexpr float kSpeedWidth = 90.0F;
constexpr float kMaxFileWidth = 420.0F;
constexpr float kButtonWidth = 110.0F;
constexpr float kTimelineHeight = 12.0F;
constexpr float kHandleWidth = 4.0F;

std::string speed_text(double speed) {
  char text[16];
  std::snprintf(text, sizeof(text), "%gx", speed);
  return text;
}

std::string format_recorded_state(const RecordedGameState& state) {
  return "Recorded game: " + std::string(msg::to_string(state.state)) + " · " + mode_label(state.mode) + " · " +
         format_elapsed(state.elapsed_s) + " · progress " + std::to_string(std::lround(state.progress_pct)) +
         "% · result " + std::string(msg::to_string(state.result));
}

}  // namespace

ReplayController::ReplayController(EventLoop& loop, Bus& bus, GamePanel& game_panel, TopBar& top_bar,
                                   std::filesystem::path recordings, std::function<void()> on_seek)
    : loop_(loop),
      bus_(bus),
      game_panel_(game_panel),
      top_bar_(top_bar),
      recordings_(std::move(recordings)),
      on_seek_(std::move(on_seek)),
      subscription_(bus.subscribe(topics::sys_online(kReplayWriter),
                                  [this](const ReceivedMessage& received) {
                                    on_replay_online(received.message.is_boolean() && received.message.get<bool>());
                                  })),
      reply_subscription_(bus.subscribe(topics::sys_reply(kReplayWriter),
                                        [this](const ReceivedMessage& received) {
                                          CheckLog log;  // the CommandSender logs an unreadable reply
                                          if (const auto reply = parse_message<msg::SysReply>(received.message, log)) {
                                            on_reply(*reply);
                                          }
                                        },
                                        ReplayMessages::Accept)),
      message_(kNoFileText) {}

ReplayController::~ReplayController() {
  cancel_start_timer();
  end_seek();
  bus_.unsubscribe(reply_subscription_);
  bus_.unsubscribe(subscription_);
}

void ReplayController::open(const std::string& file) {
  if (phase_ != Phase::kIdle) {
    return;
  }
  file_ = file;
  loading_.reset();
  recording_.reset();
  stopped_at_s_ = 0.0;
  start_at_s_ = 0.0;
  message_ = "Loading " + file;
  const auto path = recording_path(recordings_, file);
  if (!path) {
    message_ = "Not a recording file name: " + file;
    return;
  }
  try {
    loading_ = std::make_shared<RecordingStatesReader>(*path);
  } catch (const std::exception& error) {
    message_ = "Cannot read " + file + ": " + error.what();
    return;
  }
  load_next_part(loading_);
}

void ReplayController::load_next_part(const std::shared_ptr<RecordingStatesReader>& reader) {
  // The weak pointer ends the reading when another file is opened or the app closes.
  loop_.post([this, weak_reader = std::weak_ptr<RecordingStatesReader>(reader)] {
    const auto current = weak_reader.lock();
    if (!current) {
      return;
    }
    try {
      if (!current->read_some(kLinesPerPart)) {
        load_next_part(current);
        return;
      }
      recording_ = current->states();
      show_file_info();
    } catch (const std::exception& error) {
      message_ = "Cannot read " + file_ + ": " + error.what();
    }
    loading_.reset();
  });
}

void ReplayController::play(double speed) {
  if (!can_play()) {
    return;
  }
  if (phase_ == Phase::kPaused) {
    send_command(msg::Command::kReplayResume);
    paused_total_s_ += now_s() - *paused_at_s_;
    paused_at_s_.reset();
    phase_ = Phase::kPlaying;
    return;
  }
  if (!bus_.is_connected()) {
    message_ = kBusNotConnectedText;
    return;
  }
  speed_ = speed;
  stopped_at_s_ = start_at_s_;
  stop_pending_until_s_.reset();
  game_panel_.start_replay(file_, speed);
  message_ = kWaitingText;
  start_timer_ = loop_.call_after(kStartTimeout, [this] { on_start_timeout(); });
  phase_ = Phase::kStarting;
}

void ReplayController::pause() {
  if (!can_pause()) {
    return;
  }
  send_command(msg::Command::kReplayPause);
  paused_at_s_ = now_s();
  phase_ = Phase::kPaused;
}

void ReplayController::stop() {
  if (!can_stop()) {
    return;
  }
  stop_pending_until_s_.reset();
  if (phase_ == Phase::kStarting) {
    stop_pending_until_s_ = now_s() + static_cast<double>(kStartTimeout.count()) / kMsPerS;
  }
  send_command(msg::Command::kReplayStop);
  finish();
  show_file_info();  // "still playing" until the tool goes offline
}

void ReplayController::seek(double position_s) {
  if (!can_seek()) {
    return;
  }
  const double target_s = std::clamp(position_s, 0.0, duration_s());
  if (phase_ == Phase::kIdle) {
    start_at_s_ = target_s;
    stopped_at_s_ = target_s;
    return;
  }
  send_seek(target_s);
}

void ReplayController::send_seek(double position_s) {
  msg::CsCommand command;
  command.cmd = msg::Command::kReplaySeek;
  command.position_s = position_s;
  const std::optional<std::string> request_id = game_panel_.send_command(std::move(command));
  if (!request_id) {
    message_ = kNoSeekReplyText;
    return;
  }
  seek_to_s_ = position_s;
  seek_request_id_ = *request_id;
  wait_for_seek_reply(kReplyTimeout, kNoSeekReplyText);
}

void ReplayController::wait_for_seek_reply(std::chrono::milliseconds timeout, const char* timeout_text) {
  if (seek_timer_) {
    loop_.cancel(*seek_timer_);
  }
  seek_timer_ = loop_.call_after(timeout, [this, timeout_text] {
    seek_timer_.reset();
    end_seek();
    message_ = timeout_text;
  });
}

// accepted: the tool reads up to the position. The clock changes only when the tool is there, so a refused seek
// leaves the position as it was.
void ReplayController::on_reply(const msg::SysReply& reply) {
  if (!seek_to_s_ || reply.request_id != seek_request_id_) {
    return;
  }
  if (reply.result == msg::ReplyResult::kAccepted) {
    wait_for_seek_reply(kSeekTimeout, kSeekNotDoneText);
    if (on_seek_) {
      on_seek_();
    }
    return;
  }
  if (reply.result == msg::ReplyResult::kDone) {
    const double reached_s = now_s();
    started_s_ = reached_s - *seek_to_s_ / speed_;
    paused_total_s_ = 0.0;
    if (paused_at_s_) {
      paused_at_s_ = reached_s;
    }
  }
  end_seek();
  show_file_info();
}

void ReplayController::end_seek() {
  if (seek_timer_) {
    loop_.cancel(*seek_timer_);
    seek_timer_.reset();
  }
  seek_to_s_.reset();
}

void ReplayController::on_replay_online(bool is_online) {
  is_tool_online_ = is_online;
  top_bar_.set_banner(Banner::kReplay, is_online);
  if (is_online && stop_pending_until_s_) {
    const bool is_the_stopped_replay = now_s() <= *stop_pending_until_s_;
    stop_pending_until_s_.reset();
    if (is_the_stopped_replay) {
      send_command(msg::Command::kReplayStop);
    }
  }
  if (is_online && phase_ == Phase::kStarting) {
    start_clock();
    return;
  }
  // The tool goes offline when the file ends or after replay_stop.
  if (!is_online && (phase_ == Phase::kPlaying || phase_ == Phase::kPaused)) {
    finish();
  }
  if (phase_ == Phase::kIdle) {
    show_file_info();
  }
}

void ReplayController::on_bus_lost() {
  stop_pending_until_s_.reset();
  if (phase_ == Phase::kIdle && !is_tool_online_) {
    return;
  }
  on_replay_online(false);
  if (phase_ == Phase::kStarting) {
    finish();
  }
  message_ = kBusLostText;
}

void ReplayController::on_start_timeout() {
  start_timer_.reset();
  finish();
  message_ = kNotStartedText;
}

void ReplayController::start_clock() {
  cancel_start_timer();
  started_s_ = now_s() + static_cast<double>(kReplayStartDelay.count()) / kMsPerS;
  paused_at_s_.reset();
  paused_total_s_ = 0.0;
  phase_ = Phase::kPlaying;
  show_file_info();
  if (start_at_s_ > 0.0) {
    send_seek(start_at_s_);  // the tool goes there before it plays the first line
  }
}

void ReplayController::finish() {
  cancel_start_timer();
  stopped_at_s_ = seek_to_s_.value_or(played_s());  // the panel keeps showing where the replay ended
  end_seek();
  if (phase_ != Phase::kStarting) {
    start_at_s_ = 0.0;  // the next replay starts at the beginning
  }
  phase_ = Phase::kIdle;
}

void ReplayController::cancel_start_timer() {
  if (start_timer_) {
    loop_.cancel(*start_timer_);
    start_timer_.reset();
  }
}

void ReplayController::send_command(msg::Command cmd) {
  msg::CsCommand command;
  command.cmd = cmd;
  game_panel_.send_command(std::move(command));
}

void ReplayController::show_file_info() {
  if (!recording_) {
    return;  // the message says why there is none
  }
  if (phase_ == Phase::kIdle && is_tool_online_) {
    message_ = kToolBusyText;
  } else {
    message_ = file_ + " · " + std::to_string(recording_->game_states.size()) + " game states";
  }
}

double ReplayController::duration_s() const { return recording_->end_t_recv_s - recording_->start_t_recv_s; }

double ReplayController::shown_s() const { return dragged_to_s_.value_or(seek_to_s_.value_or(played_s())); }

double ReplayController::played_s() const {
  if (phase_ == Phase::kIdle || phase_ == Phase::kStarting) {
    return stopped_at_s_;
  }
  const double real_s = paused_at_s_.value_or(now_s()) - started_s_ - paused_total_s_;
  return std::clamp(real_s * speed_, 0.0, duration_s());
}

void ReplayController::refresh_files() {
  files_.clear();
  std::error_code error;
  std::filesystem::directory_iterator entry(recordings_, error);
  // No folder yet is no error: the Recorder makes it with the first game.
  for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
    const std::string name = entry->path().filename().u8string();
    std::error_code ignored;
    if (entry->is_regular_file(ignored) && recording_path(recordings_, name)) {
      files_.push_back(name);
    }
  }
  if (error && error != std::errc::no_such_file_or_directory) {
    message_ = "Cannot list the recordings: " + error.message();
  }
  // Names start with the game_id (YYYYMMDD-HHMMSS), so this is newest first. Without the extension, so that
  // <game_id>-2.jsonl comes before <game_id>.jsonl.
  std::sort(files_.begin(), files_.end(), [](const std::string& left, const std::string& right) {
    return std::filesystem::u8path(left).stem() > std::filesystem::u8path(right).stem();
  });
}

const std::vector<std::string>& ReplayController::files() const { return files_; }

bool ReplayController::can_play() const {
  return (phase_ == Phase::kPaused && bus_.is_connected()) ||
         (phase_ == Phase::kIdle && recording_ && !is_tool_online_);
}

bool ReplayController::can_pause() const { return phase_ == Phase::kPlaying && bus_.is_connected(); }

bool ReplayController::can_stop() const { return phase_ != Phase::kIdle || is_tool_online_; }

bool ReplayController::can_seek() const {
  const bool is_idle = phase_ == Phase::kIdle && !is_tool_online_;
  const bool is_replaying = phase_ == Phase::kPlaying || phase_ == Phase::kPaused;
  return recording_ && !seek_to_s_ && (is_idle || (is_replaying && bus_.is_connected()));
}

const std::string& ReplayController::message() const { return message_; }

std::string ReplayController::position_text() const {
  return recording_ ? format_elapsed(shown_s()) + " / " + format_elapsed(duration_s()) : std::string();
}

std::string ReplayController::recorded_state_text() const {
  if (!recording_) {
    return {};
  }
  const auto state = game_state_at(recording_->game_states, recording_->start_t_recv_s + shown_s());
  return state ? format_recorded_state(*state) : kNoGameStateText;
}

std::vector<std::string> ReplayController::controls() const {
  return {kChoiceControl, kChoiceControl, kPlayLabel, kPauseLabel, kStopLabel, kTimelineControl};
}

void ReplayController::draw() {
  draw_choices();
  draw_buttons();
  ImGui::PushTextWrapPos(0.0F);  // a long line wraps at the panel's edge
  ImGui::TextDisabled("%s", message_.c_str());
  if (recording_) {
    draw_position();
    ImGui::TextUnformatted(recorded_state_text().c_str());
  }
  ImGui::PopTextWrapPos();
}

void ReplayController::draw_choices() {
  ImGui::BeginDisabled(phase_ != Phase::kIdle);
  const float speed_width = theme::scaled(kSpeedWidth);
  const float room = ImGui::GetContentRegionAvail().x - speed_width - ImGui::GetStyle().ItemSpacing.x;
  ImGui::SetNextItemWidth(std::clamp(room, 1.0F, theme::scaled(kMaxFileWidth)));
  std::string chosen;
  if (ImGui::BeginCombo(kFileChoiceId, file_.empty() ? kNoFileText : file_.c_str())) {
    if (ImGui::IsWindowAppearing()) {
      refresh_files();
    }
    if (files_.empty()) {
      ImGui::TextDisabled("%s", kNoRecordingsText);
    }
    for (const std::string& name : files_) {
      if (ImGui::Selectable(name.c_str(), name == file_)) {
        chosen = name;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(speed_width);
  if (ImGui::BeginCombo(kSpeedChoiceId, speed_text(selected_speed_).c_str())) {
    for (const double speed : kReplaySpeeds) {
      if (ImGui::Selectable(speed_text(speed).c_str(), speed == selected_speed_)) {
        selected_speed_ = speed;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (!chosen.empty()) {
    open(chosen);
  }
}

void ReplayController::draw_buttons() {
  const ImVec2 size{theme::scaled(kButtonWidth), 0.0F};
  const float needed_width = 3.0F * size.x + 2.0F * ImGui::GetStyle().ItemSpacing.x;
  ImGui::SameLine();
  if (ImGui::GetContentRegionAvail().x < needed_width) {
    ImGui::NewLine();  // a narrow panel: the buttons go below the choices
  }
  if (action_button(kPlayLabel, size, can_play())) {
    play(selected_speed_);
  }
  ImGui::SameLine();
  if (action_button(kPauseLabel, size, can_pause())) {
    pause();
  }
  ImGui::SameLine();
  if (action_button(kStopLabel, size, can_stop())) {
    stop();
  }
}

void ReplayController::draw_position() {
  ImGui::TextUnformatted(position_text().c_str());
  ImGui::SameLine();
  draw_timeline();
}

// As in a video player: a click or a drag chooses the position, and the text shows it until the mouse button is
// released.
void ReplayController::draw_timeline() {
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 size{std::max(ImGui::GetContentRegionAvail().x, 1.0F), ImGui::GetTextLineHeight()};
  const double length_s = duration_s();
  ImGui::BeginDisabled(!can_seek());
  ImGui::InvisibleButton(kTimelineId, size);
  const float mouse_fraction = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / size.x, 0.0F, 1.0F);
  const double mouse_s = static_cast<double>(mouse_fraction) * length_s;
  const bool is_held = ImGui::IsItemActive();
  const bool is_released = ImGui::IsItemDeactivated();
  if (is_held || ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", format_elapsed(mouse_s).c_str());
  }
  if (is_held) {
    dragged_to_s_ = mouse_s;
  } else if (is_released && dragged_to_s_) {
    seek(*dragged_to_s_);
    dragged_to_s_.reset();
  }

  const float bar_height = theme::scaled(kTimelineHeight);
  const float top = origin.y + (size.y - bar_height) / 2.0F;  // in the middle of the text's height
  const float bottom = top + bar_height;
  const float shown_x = length_s > 0.0 ? size.x * static_cast<float>(shown_s() / length_s) : 0.0F;
  const float handle_width = theme::scaled(kHandleWidth);
  const float handle_left = origin.x + std::clamp(shown_x - handle_width / 2.0F, 0.0F,
                                                  std::max(size.x - handle_width, 0.0F));
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  draw_list->AddRectFilled({origin.x, top}, {origin.x + size.x, bottom}, ImGui::GetColorU32(ImGuiCol_FrameBg));
  draw_list->AddRectFilled({origin.x, top}, {origin.x + shown_x, bottom}, color_of(theme::kAccent));
  draw_list->AddRectFilled({handle_left, origin.y}, {handle_left + handle_width, origin.y + size.y},
                           ImGui::GetColorU32(ImGuiCol_Text));
  ImGui::EndDisabled();
}

}  // namespace ondos::control_station
