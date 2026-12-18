#include "recorder/recorder.h"

#include <cmath>
#include <iostream>
#include <utility>

#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos::control_station {
namespace {

constexpr std::string_view kConfigKey = "cs";  // the control variables of E (IF-07)
constexpr std::string_view kRecordingFolderVariable = "recording_folder";
constexpr std::string_view kRecordingTailVariable = "recording_tail_s";

constexpr std::string_view kStateSetup = "setup";
constexpr std::string_view kStateReady = "ready";
constexpr std::string_view kStatePlaying = "playing";
constexpr std::string_view kStateFinished = "finished";
constexpr std::string_view kStateEStop = "e_stop";

bool is_retained_topic(std::string_view topic) {
  const TopicInfo* info = find_topic(topic);
  return info != nullptr && info->retained;
}

std::optional<std::string> read_optional_string(const Json& object, std::string_view key) {
  const auto found = object.find(key);
  if (found == object.end() || !found->is_string()) {
    return std::nullopt;
  }
  return found->get<std::string>();
}

}  // namespace

std::vector<std::string_view> recorded_patterns() {
  return {topics::kGameState,       topics::kGameWarning,    topics::kVisionBall,         topics::kVisionMaze,
          topics::kPlanDistanceMap, topics::kPlanRoute,      topics::kVisionStatus,       topics::kVisionEvent,
          topics::kVisionEditState, topics::kAiTargetTilt,   topics::kControlTargetTilt,  topics::kAiStatus,
          topics::kPlatformState,   topics::kGloveState,     topics::kCsCommand,          topics::kCsVariablesAll,
          topics::kSysReplyAll,     topics::kVariablesSpecAll, topics::kSysOnlineAll};
}

Recorder::Recorder(RecorderSettings settings, Clock clock, Resubscribe resubscribe)
    : settings_(std::move(settings)),
      clock_(std::move(clock)),
      resubscribe_(std::move(resubscribe)),
      active_tail_s_(settings_.recording_tail_s) {}

void Recorder::on_message(std::string_view topic, const Json& msg, double t_recv_s) {
  apply_recording_settings(topic, msg);
  if (is_retained_topic(topic)) {
    retained_.keep(std::string(topic), msg, t_recv_s);
  }
  if (topic == topics::kGameState) {
    if (const auto game_state = read_game_state(msg)) {
      on_game_state(*game_state, t_recv_s);
    }
  }
  if (!file_ || is_setup_during_tail_) {
    return;
  }
  write_line(RecordingLine{t_recv_s, std::string(topic), msg});
}

void Recorder::open_file(const std::string& game_id) {
  if (!game_state_ || game_state_->game_id != game_id) {
    return;
  }
  RecordingHeader header;
  header.game_id = game_id;
  header.maze_id = game_state_->maze_id.value_or("");
  header.mode = game_state_->mode;
  header.start_time_s = clock_();
  header.git_commit = settings_.git_commit;

  const std::filesystem::path path = RecordingWriter::free_path(settings_.recording_folder, game_id);
  file_ = std::make_unique<RecordingWriter>(path, header);
  file_->flush();  // the file is there, with its header, as soon as the game is
  active_game_id_ = game_id;
  is_setup_during_tail_ = false;
  active_tail_s_ = settings_.recording_tail_s;
  tail_started_at_s_.reset();
  write_snapshot(header.start_time_s);
  resubscribe_();
  std::cout << "recording " << std::filesystem::absolute(path).u8string() << std::endl;
}

void Recorder::close_file() {
  cancel_tail();
  file_.reset();
  active_game_id_.reset();
  is_setup_during_tail_ = false;
  active_tail_s_ = settings_.recording_tail_s;
  game_state_.reset();
  written_retained_.clear();
}

void Recorder::tick() {
  if (!tail_started_at_s_ || clock_() - *tail_started_at_s_ < active_tail_s_) {
    return;
  }
  close_file();
}

bool Recorder::is_recording() const { return file_ != nullptr; }

std::optional<Recorder::GameState> Recorder::read_game_state(const Json& msg) {
  if (!msg.is_object()) {
    return std::nullopt;
  }
  const auto state = read_optional_string(msg, "state");
  if (!state) {
    return std::nullopt;
  }
  return GameState{*state, read_optional_string(msg, "game_id"), read_optional_string(msg, "maze_id"),
                   read_optional_string(msg, "mode").value_or("")};
}

// The recording settings are two variables of the cs key (IF-07): their start values arrive in cs/variables_spec,
// later changes in cs/variables/cs.
void Recorder::apply_recording_settings(std::string_view topic, const Json& msg) {
  if (!msg.is_object()) {
    return;
  }
  if (topic == topics::variables_spec(kConfigKey)) {
    const auto variables = msg.find("variables");
    if (variables == msg.end() || !variables->is_array()) {
      return;
    }
    for (const Json& variable : *variables) {
      const auto name = variable.is_object() ? read_optional_string(variable, "name") : std::nullopt;
      if (name && variable.contains("value")) {
        apply_recording_setting(*name, variable.at("value"));
      }
    }
    return;
  }
  if (topic == topics::cs_variables(kConfigKey)) {
    for (const auto& [name, value] : msg.items()) {
      apply_recording_setting(name, value);
    }
  }
}

void Recorder::apply_recording_setting(std::string_view name, const Json& value) {
  if (!is_variable_name(kConfigKey, name)) {
    return;
  }
  if (name == kRecordingFolderVariable && value.is_string() && !value.get<std::string>().empty()) {
    settings_.recording_folder = std::filesystem::u8path(value.get<std::string>());
  }
  if (name == kRecordingTailVariable && value.is_number() && value.get<double>() >= 0.0) {
    settings_.recording_tail_s = value.get<double>();
  }
}

void Recorder::on_game_state(const GameState& game_state, double t_recv_s) {
  if (game_state.state == kStateSetup) {
    if (file_ && !tail_started_at_s_) {
      close_file();
    } else if (file_) {
      is_setup_during_tail_ = true;  // the setup of the next game: this file keeps its tail but takes nothing new
    }
    return;
  }
  const bool is_new_game = game_state.state == kStateReady && game_state.game_id && !game_state.game_id->empty() &&
                           game_state.game_id != active_game_id_;
  if (is_new_game) {
    close_file();
    game_state_ = game_state;
    open_file(*game_state.game_id);
  }
  if (!file_ || game_state.game_id != active_game_id_) {
    return;
  }
  if (game_state.state == kStatePlaying) {
    is_setup_during_tail_ = false;
    cancel_tail();
  } else if (game_state.state == kStateFinished || game_state.state == kStateEStop) {
    start_tail(t_recv_s);
  } else {
    cancel_tail();
  }
}

void Recorder::start_tail(double t_recv_s) {
  if (!tail_started_at_s_) {
    tail_started_at_s_ = t_recv_s;
  }
}

void Recorder::cancel_tail() { tail_started_at_s_.reset(); }

// The retained messages the file needs to be replayed alone, stamped with the time the file opened.
void Recorder::write_snapshot(double received_at_s) {
  for (const RecordingLine& line : retained_.snapshot(game_state_->maze_id)) {
    write_line(RecordingLine{received_at_s, line.topic, line.message});
  }
}

void Recorder::write_line(const RecordingLine& line) {
  if (is_retained_topic(line.topic)) {
    std::string text = line.message.dump();
    const auto written = written_retained_.find(line.topic);
    if (written != written_retained_.end() && written->second == text) {
      return;
    }
    written_retained_[line.topic] = std::move(text);
  }
  file_->write(line);
  file_->flush();
}

}  // namespace ondos::control_station
