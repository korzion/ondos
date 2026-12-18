#include "app/status_panel.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

// Every maze plate carries 4 ArUco markers on its corners (section 5.5).
constexpr int kPlateMarkerCount = 4;
constexpr std::string_view kReplayWriter = "replay";
constexpr char kReplayMark[] = " (replay)";

// A missing source is shown in red, so it stands out.
constexpr ImVec4 kMissingColor{0.95F, 0.30F, 0.30F, 1.00F};

std::string format_vision_status(const msg::VisionStatus& m) {
  const std::string camera = m.is_camera_ok ? "camera OK" : "camera fault";
  const std::string calibration = m.is_calibrated ? "calibrated" : "not calibrated";
  return "Vision: " + camera + ", " + calibration + ", markers " + std::to_string(m.markers_found) + "/" +
         std::to_string(kPlateMarkerCount) + ", " + std::to_string(std::lround(m.fps_hz)) + " fps";
}

std::string format_glove_state(const msg::GloveState& m) {
  // Calibration and battery come from the glove itself, so they mean nothing while it is not connected.
  if (!m.is_connected) {
    return "Glove: not connected";
  }
  const std::string calibration = m.is_calibrated ? "calibrated" : "not calibrated";
  return "Glove: connected, " + calibration + ", battery " + std::to_string(m.battery_pct) + "%";
}

std::string format_ai_status(const msg::AiStatusMessage& m) {
  const std::string policy = m.policy ? " (" + std::string(msg::to_string(*m.policy)) + ")" : std::string();
  return "AI: " + std::string(msg::to_string(m.active_controller)) + " controller, " +
         std::string(msg::to_string(m.status)) + policy;
}

// Texts from section 5.5. Section 5.5 has "Maze OK – press Resume", but the panel shows this line in every game
// state, not only while paused, so it leaves out "press Resume".
std::string format_edit_state(const msg::VisionEditState& m) {
  if (m.state == msg::EditState::kClear && !m.reason) {
    return "Maze OK";
  }
  if (m.state == msg::EditState::kClear && m.reason == msg::EditReason::kNoPath) {
    return "No path to the exit";
  }
  return "Maze: " + std::string(m.reason ? msg::to_string(*m.reason) : msg::to_string(m.state));
}

// The bus has checked the message already; a message the struct cannot read gives no line.
template <typename Message>
std::optional<std::string> format_as(const Json& msg, std::string (*format)(const Message&)) {
  CheckLog log;
  const std::optional<Message> message = parse_message<Message>(msg, log);
  if (!message) {
    return std::nullopt;
  }
  return format(*message);
}

std::optional<std::string> format_status(std::string_view topic, const Json& msg) {
  if (topic == topics::kVisionStatus) {
    return format_as<msg::VisionStatus>(msg, format_vision_status);
  }
  if (topic == topics::kGloveState) {
    return format_as<msg::GloveState>(msg, format_glove_state);
  }
  if (topic == topics::kAiStatus) {
    return format_as<msg::AiStatusMessage>(msg, format_ai_status);
  }
  return format_as<msg::VisionEditState>(msg, format_edit_state);
}

bool is_replayed(const Json& msg) {
  const auto writer = msg.find("writer");
  return writer != msg.end() && writer->is_string() && writer->get<std::string>() == kReplayWriter;
}

// The text of a missing line; ai/status has none, its line is hidden instead.
std::string missing_text(std::string_view topic) {
  if (topic == topics::kVisionStatus) {
    return "Vision: no status";
  }
  if (topic == topics::kGloveState) {
    return "Glove: not connected";
  }
  if (topic == topics::kVisionEditState) {
    return "Maze: not clear";
  }
  return {};
}

}  // namespace

StatusPanel::StatusPanel(Bus& bus)
    : bus_(bus),
      lines_{{{topics::kVisionStatus, {}, true, false},
              {topics::kGloveState, {}, true, false},
              {topics::kAiStatus, {}, true, false},
              {topics::kVisionEditState, {}, true, false}}} {
  for (StatusLine& status_line : lines_) {
    set_missing(status_line.topic);
    subscriptions_.push_back(bus.subscribe(
        std::string(status_line.topic),
        [this](const ReceivedMessage& received) { on_status(received.topic, received.message); },
        ReplayMessages::Accept));
  }
}

StatusPanel::~StatusPanel() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

void StatusPanel::on_status(std::string_view topic, const Json& msg) {
  StatusLine* status_line = find_line(topic);
  if (status_line == nullptr) {
    return;
  }
  const std::optional<std::string> text = format_status(topic, msg);
  if (!text) {
    return;
  }
  status_line->text = *text + (is_replayed(msg) ? kReplayMark : "");
  status_line->is_missing = false;
  status_line->is_hidden = false;
}

void StatusPanel::set_missing(std::string_view topic) {
  StatusLine* status_line = find_line(topic);
  if (status_line == nullptr) {
    return;
  }
  status_line->is_missing = true;
  status_line->text = missing_text(topic);
  status_line->is_hidden = status_line->text.empty();
}

void StatusPanel::draw() const {
  for (const StatusLine& status_line : lines_) {
    if (status_line.is_hidden) {
      continue;
    }
    if (status_line.is_missing) {
      ImGui::PushStyleColor(ImGuiCol_Text, kMissingColor);
    }
    ImGui::TextUnformatted(status_line.text.c_str());
    if (status_line.is_missing) {
      ImGui::PopStyleColor();
    }
  }
}

std::string StatusPanel::line(std::string_view topic) const {
  const StatusLine* status_line = find_line(topic);
  if (status_line == nullptr || status_line->is_hidden) {
    return {};
  }
  return status_line->text;
}

bool StatusPanel::is_missing(std::string_view topic) const {
  const StatusLine* status_line = find_line(topic);
  return status_line != nullptr && status_line->is_missing;
}

const StatusPanel::StatusLine* StatusPanel::find_line(std::string_view topic) const {
  const auto found = std::find_if(lines_.begin(), lines_.end(),
                                  [topic](const StatusLine& status_line) { return status_line.topic == topic; });
  return found == lines_.end() ? nullptr : &*found;
}

StatusPanel::StatusLine* StatusPanel::find_line(std::string_view topic) {
  return const_cast<StatusLine*>(std::as_const(*this).find_line(topic));
}

}  // namespace ondos::control_station
