#include "app/topic_health_monitor.h"

#include <imgui.h>

#include <array>
#include <iomanip>
#include <sstream>
#include <utility>

#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerS = 1000.0;

// Max delays of the Control Station reader rows (interface appendix).
constexpr int kDeviceStateMaxDelayMs = 200;  // platform/state, glove/state (IF-02)
constexpr int kBallMaxDelayMs = 200;         // IF-04
constexpr int kVisionStatusMaxDelayMs = 3000;  // IF-04
constexpr int kAiStatusMaxDelayMs = 1000;      // IF-06

// E.8 does not say how long the two-writer warning stays on. As in the TypeScript app: while the last message from a
// wrong writer is at most this old, the longest max delay above.
constexpr double kWrongWriterHoldS = kVisionStatusMaxDelayMs / kMsPerS;

struct WatchedTopic {
  std::string_view topic;
  std::optional<int> max_delay_ms;  // empty where the appendix gives none (events, topics others time out)
};

// Every topic the app reads (IF-07), in the order of the table. vision/image is left out: it has no envelope, and the
// Camera panel subscribes to it only while open.
constexpr std::array<WatchedTopic, 14> kWatchedTopics{{
    {topics::kGameState, constants::kGameStateMaxAgeMs},
    {topics::kPlatformState, kDeviceStateMaxDelayMs},
    {topics::kGloveState, kDeviceStateMaxDelayMs},
    {topics::kVisionBall, kBallMaxDelayMs},
    {topics::kVisionStatus, kVisionStatusMaxDelayMs},
    {topics::kAiStatus, kAiStatusMaxDelayMs},
    {topics::kVisionEditState, std::nullopt},
    {topics::kVisionMaze, std::nullopt},
    {topics::kPlanDistanceMap, std::nullopt},
    {topics::kPlanRoute, std::nullopt},
    {topics::kVisionEvent, std::nullopt},
    {topics::kGameWarning, std::nullopt},
    {topics::kAiTargetTilt, std::nullopt},
    {topics::kControlTargetTilt, std::nullopt},
}};

// Replay is started on demand and is normally offline, so it is not listed.
constexpr std::array<std::string_view, 6> kListedPrograms{"bridge",       "vision", "auto_controller",
                                                          "game_manager", "cs_app", "recorder"};

constexpr char kNoValueText[] = "\xE2\x80\x93";  // an en dash
constexpr char kOkText[] = "OK";
constexpr char kMissingText[] = "Missing";
constexpr char kNoDataText[] = "No data yet";

constexpr char kTableId[] = "##topics";
constexpr char kDetailsPopup[] = "##topic_details";
constexpr int kColumnCount = 3;

std::string format_age(const std::optional<double>& last_t_recv_s, double now_s) {
  if (!last_t_recv_s) {
    return kNoValueText;
  }
  std::ostringstream text;
  text << std::fixed << std::setprecision(1) << now_s - *last_t_recv_s << " s";
  return text.str();
}

std::string format_max_delay(const std::optional<int>& max_delay_ms) {
  if (!max_delay_ms) {
    return kNoValueText;
  }
  std::ostringstream text;
  text << *max_delay_ms / kMsPerS << " s";
  return text.str();
}

// A topic with a max delay is missing when it never came or came longer ago than that.
bool is_topic_missing(const std::optional<int>& max_delay_ms, const std::optional<double>& last_t_recv_s,
                      double now_s) {
  if (!max_delay_ms) {
    return false;
  }
  return !last_t_recv_s || (now_s - *last_t_recv_s) * kMsPerS > *max_delay_ms;
}

StatusLevel level_of(const TopicRow& row) {
  return row.is_unhealthy ? StatusLevel::kFault : StatusLevel::kOk;
}

// The row's status with its icon; a topic without a max delay that never came has a ring, not a tick.
void draw_status(const TopicRow& row) {
  if (row.status == kNoDataText) {
    const float size = ImGui::GetFontSize();
    draw_icon(ImGui::GetWindowDrawList(), Icon::kNone, ImGui::GetCursorScreenPos(), size, color_of(theme::kTextMuted),
              color_of(theme::kOnStatus));
    ImGui::Dummy(ImVec2(size, size));
    ImGui::SameLine();
  } else {
    status_icon(level_of(row));
  }
  ImGui::PushTextWrapPos(0.0F);  // the two-writer warning is longer than the column of a small window
  ImGui::TextUnformatted(row.status.c_str());
  ImGui::PopTextWrapPos();
}

// "Details in pop-ups" (#327): what the table has no column for, and the status on one line.
void draw_details(const TopicRow& row) {
  if (!ImGui::BeginPopup(kDetailsPopup)) {
    return;
  }
  ImGui::TextUnformatted(std::string(row.topic).c_str());
  ImGui::TextUnformatted(("Status: " + row.status).c_str());
  ImGui::TextUnformatted(("Writer: " + row.writer).c_str());
  ImGui::TextUnformatted(("Max delay: " + row.max_delay).c_str());
  ImGui::TextUnformatted(("seq: " + row.seq).c_str());
  ImGui::EndPopup();
}

}  // namespace

TopicHealthMonitor::TopicHealthMonitor(Bus& bus, TestLog health_log, MissingChange on_missing_change)
    : bus_(bus), health_log_(std::move(health_log)), on_missing_change_(std::move(on_missing_change)) {
  for (const WatchedTopic& watched : kWatchedTopics) {
    TopicHealth health;
    health.expected_writer = find_topic(watched.topic)->writer;
    health.max_delay_ms = watched.max_delay_ms;
    health.shown = {watched.topic, kNoValueText, kNoValueText, format_max_delay(watched.max_delay_ms),
                    kNoValueText,  kNoValueText, false};
    topics_.push_back(std::move(health));
    subscriptions_.push_back(bus.subscribe(std::string(watched.topic), [this](const ReceivedMessage& received) {
      on_message(received.topic, received.message.value("writer", std::string()),
                 received.message.value("seq", std::uint64_t{0}), received.t_recv_s);
    }));
  }
  for (const std::string_view program : kListedPrograms) {
    programs_.push_back({program, false});
    subscriptions_.push_back(
        bus.subscribe(topics::sys_online(program), [this, program](const ReceivedMessage& received) {
          on_online(program, received.message.is_boolean() && received.message.get<bool>());
        }));
  }
}

TopicHealthMonitor::~TopicHealthMonitor() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

void TopicHealthMonitor::on_message(std::string_view topic, std::string_view writer, std::uint64_t seq,
                                    double t_recv_s) {
  TopicHealth* health = find_topic_health(topic);
  if (health == nullptr) {
    return;
  }
  health->last_t_recv_s = t_recv_s;
  health->shown.writer = writer;
  health->shown.seq = std::to_string(seq);
  // E.8: every topic has one writer. Stand-ins use the real program id, so they are not wrong writers.
  if (writer != health->expected_writer) {
    health->last_wrong_writer = writer;
    health->last_wrong_t_recv_s = t_recv_s;
  }
}

void TopicHealthMonitor::on_online(std::string_view program, bool is_online) {
  for (ProgramState& state : programs_) {
    if (state.program == program) {
      state.is_online = is_online;
    }
  }
}

void TopicHealthMonitor::check_topics(double now_s) {
  for (TopicHealth& health : topics_) {
    update_missing(health, now_s);
    health.shown.age = format_age(health.last_t_recv_s, now_s);
    const bool has_two_writers =
        health.last_wrong_t_recv_s && now_s - *health.last_wrong_t_recv_s <= kWrongWriterHoldS;
    // The two-writer warning wins: the data on the topic cannot be trusted even when fresh.
    if (has_two_writers) {
      health.shown.status =
          "Two writers: " + std::string(health.expected_writer) + ", " + health.last_wrong_writer;
    } else if (health.is_missing) {
      health.shown.status = kMissingText;
    } else {
      health.shown.status = health.last_t_recv_s ? kOkText : kNoDataText;
    }
    health.shown.is_unhealthy = health.is_missing || has_two_writers;
  }
}

std::vector<TopicRow> TopicHealthMonitor::rows() const {
  std::vector<TopicRow> rows;
  rows.reserve(topics_.size());
  for (const TopicHealth& health : topics_) {
    rows.push_back(health.shown);
  }
  return rows;
}

const std::vector<ProgramState>& TopicHealthMonitor::programs() const { return programs_; }

TopicHealthMonitor::TopicHealth* TopicHealthMonitor::find_topic_health(std::string_view topic) {
  for (TopicHealth& health : topics_) {
    if (health.shown.topic == topic) {
      return &health;
    }
  }
  return nullptr;
}

void TopicHealthMonitor::update_missing(TopicHealth& health, double now_s) {
  const bool is_missing = is_topic_missing(health.max_delay_ms, health.last_t_recv_s, now_s);
  if (is_missing == health.is_missing) {
    return;
  }
  health.is_missing = is_missing;
  health_log_.write_line({{"t_s", now_s}, {"topic", health.shown.topic}, {"is_missing", is_missing}});
  on_missing_change_(health.shown.topic, is_missing);
}

void TopicHealthMonitor::draw() const {
  draw_programs();
  draw_table();
}

// One badge per program, as many on a line as fit.
void TopicHealthMonitor::draw_programs() const {
  const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  const float spacing = ImGui::GetStyle().ItemSpacing.x * 2.0F;
  bool is_first = true;
  for (const ProgramState& state : programs_) {
    const std::string text = std::string(state.program) + (state.is_online ? ": online" : ": offline");
    const float width = ImGui::GetFontSize() + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(text.c_str()).x;
    if (!is_first && ImGui::GetItemRectMax().x + spacing + width <= right) {
      ImGui::SameLine(0.0F, spacing);
    }
    is_first = false;
    status_icon(state.is_online ? StatusLevel::kOk : StatusLevel::kFault);
    ImGui::PushStyleColor(ImGuiCol_Text, state.is_online ? theme::kText : theme::kFault);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
  }
}

void TopicHealthMonitor::draw_table() const {
  if (!ImGui::BeginTable(kTableId, kColumnCount, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
    return;
  }
  ImGui::TableSetupColumn("Topic");
  ImGui::TableSetupColumn("Age");
  ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableHeadersRow();
  for (const TopicHealth& health : topics_) {
    const TopicRow& row = health.shown;
    ImGui::PushID(row.topic.data());
    ImGui::PushStyleColor(ImGuiCol_Text, row.is_unhealthy ? theme::kFault : theme::kText);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    const bool is_clicked =
        ImGui::Selectable(std::string(row.topic).c_str(), false, ImGuiSelectableFlags_SpanAllColumns);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(row.age.c_str());
    ImGui::TableNextColumn();
    draw_status(row);
    ImGui::PopStyleColor();
    if (is_clicked) {
      ImGui::OpenPopup(kDetailsPopup);
    }
    draw_details(row);
    ImGui::PopID();
  }
  ImGui::EndTable();
}

}  // namespace ondos::control_station
