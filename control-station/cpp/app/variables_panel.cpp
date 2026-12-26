#include "app/variables_panel.h"

#include <imgui.h>

#include <algorithm>
#include <iostream>
#include <set>
#include <utility>

#include "app/theme.h"
#include "app/variable_row.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

// IF-07 cs/variables/<key>: "while sliding for live variables (10 per second max)".
constexpr double kMaxLiveSendsPerS = 10.0;
constexpr double kLiveSendIntervalS = 1.0 / kMaxLiveSendsPerS;

constexpr std::string_view kSpecSuffix = "/variables_spec";
constexpr char kControlId[] = "##value";
// A section with more rows starts folded (vision has 26), so the sections under it stay in reach.
constexpr std::size_t kMaxRowsOpenAtStart = 10;
// Tighter than the theme's, as in the prototype of #327: the panel has many rows.
constexpr ImVec2 kRowFramePadding{8.0F, 5.0F};
constexpr float kRowSpacingY = 6.0F;
constexpr int kRowStyleVars = 3;            // frame padding, item spacing and the rule
constexpr float kRowRule = 1.0F;            // the line between two rows
constexpr float kMinControlWidth = 120.0F;  // with less room beside the name, the control goes under it
constexpr float kTooltipWidthEm = 22.0F;
// A reply usually comes within a few frames; "waiting" shown sooner would flicker while a live slider is dragged.
constexpr double kWaitingShownAfterS = 0.25;
constexpr char kNotLiveTag[] = "not live";
// Section 6.3: "next" variables take effect at the next start, maze read or game, not at once.
constexpr char kNotLiveTooltip[] = "Takes effect at the next start, maze read or game";
constexpr char kUnsentStatus[] = "not sent, bus not connected";
constexpr char kNoSpecsText[] = "No module has published its variables yet.";
constexpr char kNumberFormat[] = "%g";  // a number input shows what was typed

// <key>/variables_spec -> key.
std::string key_of(std::string_view topic) { return std::string(topic.substr(0, topic.size() - kSpecSuffix.size())); }

std::string slider_format(int decimals) { return "%." + std::to_string(decimals) + "f"; }

double number_or(const Json& value, double fallback) { return value.is_number() ? value.get<double>() : fallback; }

float text_width(std::string_view text) { return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x; }

// The bar of a section: the key, and the program that owns it on the right. Raised, not the selection colour, since
// it is a heading and not a chosen entry. True while the section is open.
bool draw_section_bar(const std::string& key, bool is_open_at_start) {
  ImGui::PushStyleColor(ImGuiCol_Header, theme::kRaised);
  bool is_open = false;
  {
    const theme::FontScope heading(theme::fonts().bold, theme::kHeadingSize);
    is_open = ImGui::CollapsingHeader(key.c_str(), is_open_at_start ? ImGuiTreeNodeFlags_DefaultOpen : 0);
  }
  ImGui::PopStyleColor();
  const std::string owner(config_key_owner(key));
  const ImVec2 top_left = ImGui::GetItemRectMin();
  const ImVec2 bottom_right = ImGui::GetItemRectMax();
  const ImVec2 place{bottom_right.x - ImGui::GetStyle().FramePadding.x - text_width(owner),
                     (top_left.y + bottom_right.y - ImGui::GetFontSize()) / 2.0F};
  ImGui::GetWindowDrawList()->AddText(place, color_of(theme::kTextMuted), owner.c_str());
  return is_open;
}

// ImGui's InputText writes into a char buffer; this lets it grow a std::string (as imgui_stdlib does).
int resize_text(ImGuiInputTextCallbackData* data) {
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    auto* text = static_cast<std::string*>(data->UserData);
    text->resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = text->data();
  }
  return 0;
}

}  // namespace

VariablesPanel::VariablesPanel(Bus& bus, CommandSender& sender, UiLog& ui_log)
    : bus_(bus),
      sender_(sender),
      ui_log_(ui_log),
      subscription_(bus.subscribe(std::string(topics::kVariablesSpecAll),
                                  [this](const ReceivedMessage& received) { on_spec(received); })) {}

VariablesPanel::~VariablesPanel() { bus_.unsubscribe(subscription_); }

void VariablesPanel::render(const std::string& key, const msg::VariablesSpec& spec) {
  const std::vector<msg::VariableSpecEntry> entries = shown_variables(key, spec);
  std::vector<Row>& old_rows = sections_[key];
  for (Row& row : old_rows) {
    const auto has_name = [&row](const msg::VariableSpecEntry& entry) { return entry.name == row.spec.name; };
    const bool is_kept = std::any_of(entries.begin(), entries.end(), has_name);
    if (!is_kept) {
      forget_change(row);
      ui_log_.log_variable_removed(key, row.spec.name);  // test E-T5
    }
  }

  std::vector<Row> rows;
  for (const msg::VariableSpecEntry& entry : entries) {
    const auto old = std::find_if(old_rows.begin(), old_rows.end(),
                                  [&entry](const Row& row) { return row.spec.name == entry.name; });
    if (old == old_rows.end()) {
      Row row;
      row.spec = entry;
      rows.push_back(std::move(row));
      ui_log_.log_variable_built(built_variable(key, entry));  // test E-T5
      continue;
    }
    Row row = std::move(*old);
    const bool is_rebuilt = !is_same_layout(row.spec, entry);
    row.spec = entry;
    if (is_rebuilt) {
      // A new control: the old one's drag or typing ends, and its change no longer decides what the row shows.
      ++row.generation;
      row.is_editing = false;
      forget_change(row);
      row.logged_value = nullptr;  // what the new control shows is logged, also when it is the same value
      ui_log_.log_variable_built(built_variable(key, entry));  // test E-T5
    }
    rows.push_back(std::move(row));
  }
  old_rows = std::move(rows);
  log_shown_values(key);
}

void VariablesPanel::apply(const std::string& key, const std::string& name, const Json& value) {
  Row* row = find_row(key, name);
  if (row == nullptr) {
    return;
  }
  ui_log_.log_variable_value(key, name, ValueSetBy::kUser, logged_value(row->spec, value));  // test E-T5
  row->logged_value = nullptr;  // what the app shows after the reply is logged, also when it is the person's value
  forget_change(*row);
  row->request_id = sender_.send_variable_change(key, name, value);
  row->is_unsent = !row->request_id;
  row->sent_value = value;
  log_shown_values(key);  // a change that was not sent shows the spec again
}

void VariablesPanel::update() {
  for (auto& [key, rows] : sections_) {
    for (Row& row : rows) {
      row.is_editing = row.is_editing && row.was_drawn;  // ImGui lets go of a control that is not drawn
      row.was_drawn = false;
    }
    log_shown_values(key);
  }
}

void VariablesPanel::draw() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, theme::scaled(kRowFramePadding));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, theme::scaled(kRowSpacingY)));
  ImGui::PushStyleVar(ImGuiStyleVar_SeparatorSize, theme::scaled(kRowRule));
  const RowLayout layout = row_layout();
  std::vector<Change> changes;
  bool has_rows = false;
  for (auto& [key, rows] : sections_) {
    if (rows.empty()) {
      continue;  // IF-07: no spec, no sliders for that module
    }
    if (has_rows) {
      ImGui::Spacing();  // a little page above the next section's bar
    }
    has_rows = true;
    draw_section(key, rows, layout, changes);
  }
  if (!has_rows) {
    ImGui::TextDisabled("%s", kNoSpecsText);
  }
  ImGui::PopStyleVar(kRowStyleVars);
  // Sent after drawing: a send may bring a new spec, which replaces the rows drawn above.
  for (const Change& change : changes) {
    apply(change.key, change.name, change.value);
  }
}

std::vector<std::string> VariablesPanel::controls() const { return {}; }

std::vector<std::string> VariablesPanel::names(std::string_view key) const {
  std::vector<std::string> shown;
  const auto section = sections_.find(key);
  if (section != sections_.end()) {
    for (const Row& row : section->second) {
      shown.push_back(row.spec.name);
    }
  }
  return shown;
}

std::optional<Json> VariablesPanel::shown_value(std::string_view key, std::string_view name) const {
  const Row* row = find_row(key, name);
  return row == nullptr ? std::nullopt : std::optional<Json>(value_of(*row));
}

std::string VariablesPanel::status(std::string_view key, std::string_view name) const {
  const Row* row = find_row(key, name);
  return row == nullptr ? std::string() : status_of(*row);
}

std::optional<ScreenRect> VariablesPanel::control_rect(std::string_view key, std::string_view name) const {
  const Row* row = find_row(key, name);
  return row == nullptr ? std::nullopt : row->rect;
}

void VariablesPanel::on_spec(const ReceivedMessage& received) {
  const std::string key = key_of(received.topic);
  if (!is_config_key(key)) {
    return;
  }
  CheckLog log;
  const auto spec = parse_message<msg::VariablesSpec>(received.message, log);
  if (!spec) {
    std::cerr << "cs_app: " << received.topic << ": not a variables_spec, ignored" << std::endl;
    return;
  }
  render(key, *spec);
}

std::vector<msg::VariableSpecEntry> VariablesPanel::shown_variables(const std::string& key,
                                                                   const msg::VariablesSpec& spec) {
  std::vector<msg::VariableSpecEntry> shown;
  std::set<std::string, std::less<>> names;
  for (const msg::VariableSpecEntry& entry : spec.variables) {
    std::optional<std::string> problem = find_spec_problem(entry);
    if (!problem && names.count(entry.name) > 0) {
      problem = "listed twice";
    }
    if (problem) {
      std::cerr << "cs_app: " << key << kSpecSuffix << ": skipped " << entry.name << ": " << *problem << std::endl;
      continue;
    }
    names.insert(entry.name);
    shown.push_back(entry);
  }
  return shown;
}

const VariablesPanel::Row* VariablesPanel::find_row(std::string_view key, std::string_view name) const {
  const auto section = sections_.find(key);
  if (section == sections_.end()) {
    return nullptr;
  }
  const auto found = std::find_if(section->second.begin(), section->second.end(),
                                  [name](const Row& row) { return row.spec.name == name; });
  return found == section->second.end() ? nullptr : &*found;
}

VariablesPanel::Row* VariablesPanel::find_row(std::string_view key, std::string_view name) {
  return const_cast<Row*>(std::as_const(*this).find_row(key, name));
}

bool VariablesPanel::is_waiting(const Row& row) const {
  if (!row.request_id) {
    return false;
  }
  const TrackedRequest* request = sender_.tracker().find(*row.request_id);
  return request != nullptr && std::any_of(request->replies.begin(), request->replies.end(),
                                           [](const ProgramReply& reply) { return is_listening(reply.state); });
}

Json VariablesPanel::value_of(const Row& row) const {
  if (row.is_editing) {
    return row.edit_value;
  }
  return is_waiting(row) ? row.sent_value : row.spec.value;
}

std::string VariablesPanel::status_of(const Row& row) const {
  if (row.is_unsent) {
    return kUnsentStatus;
  }
  if (!row.request_id) {
    return {};
  }
  const TrackedRequest* request = sender_.tracker().find(*row.request_id);
  if (request == nullptr) {
    return {};
  }
  const std::string text = describe(*request);
  return text == "done" ? std::string() : text;  // a plain done shows only in the value
}

// A rejected or failed change, a program that went offline and a change that was not sent are faults; no reply and a
// done with a note (a value limited to its range) need a look.
StatusLevel VariablesPanel::level_of(const Row& row) const {
  if (row.is_unsent) {
    return StatusLevel::kFault;
  }
  const TrackedRequest* request = row.request_id ? sender_.tracker().find(*row.request_id) : nullptr;
  if (request == nullptr) {
    return StatusLevel::kOk;
  }
  const bool is_fault = std::any_of(request->replies.begin(), request->replies.end(), [](const ProgramReply& reply) {
    return reply.state == ReplyState::kRejected || reply.state == ReplyState::kFailed ||
           reply.state == ReplyState::kWentOffline;
  });
  return is_fault ? StatusLevel::kFault : StatusLevel::kWarning;
}

void VariablesPanel::forget_change(Row& row) {
  if (row.request_id) {
    sender_.forget(*row.request_id);
  }
  row.request_id.reset();
  row.is_unsent = false;
}

void VariablesPanel::log_shown_values(const std::string& key) {
  for (Row& row : sections_[key]) {
    if (row.is_editing || is_waiting(row)) {
      continue;  // the person's value, logged by apply when it was sent
    }
    const Json shown = logged_value(row.spec, value_of(row));
    if (shown != row.logged_value) {
      row.logged_value = shown;
      ui_log_.log_variable_value(key, row.spec.name, ValueSetBy::kApp, shown);  // test E-T5
    }
  }
}

VariablesPanel::RowLayout VariablesPanel::row_layout() const {
  float name_width = 0.0F;
  for (const auto& [key, rows] : sections_) {
    for (const Row& row : rows) {
      name_width = std::max(name_width, text_width(row.spec.name));
    }
  }
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float note_width =
      std::max(text_width(kNotLiveTag), text_width(state_text(ReplyState::kInProgress)));  // the longest notes
  RowLayout layout;
  layout.note_left = ImGui::GetContentRegionAvail().x - note_width;
  layout.control_left = name_width + spacing;
  layout.control_width = layout.note_left - spacing - layout.control_left;
  if (layout.control_width < theme::scaled(kMinControlWidth)) {
    layout.is_stacked = true;
    layout.control_left = 0.0F;
    layout.control_width = ImGui::GetContentRegionAvail().x;
  }
  return layout;
}

void VariablesPanel::draw_section(const std::string& key, std::vector<Row>& rows, const RowLayout& layout,
                                  std::vector<Change>& changes) {
  if (!draw_section_bar(key, rows.size() <= kMaxRowsOpenAtStart)) {
    return;
  }
  ImGui::PushID(key.c_str());
  bool is_first = true;
  for (Row& row : rows) {
    if (!is_first) {
      ImGui::Separator();
    }
    is_first = false;
    if (std::optional<Json> value = draw_row(row, layout)) {
      changes.push_back(Change{key, row.spec.name, std::move(*value)});
    }
  }
  ImGui::PopID();
}

std::optional<Json> VariablesPanel::draw_row(Row& row, const RowLayout& layout) {
  const float left = ImGui::GetCursorPosX();
  if (!layout.is_stacked) {
    ImGui::AlignTextToFramePadding();
  }
  ImGui::TextUnformatted(row.spec.name.c_str());
  if (ImGui::BeginItemTooltip()) {
    ImGui::PushTextWrapPos(kTooltipWidthEm * ImGui::GetFontSize());
    ImGui::TextUnformatted(row.spec.description.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
  if (layout.is_stacked) {
    ImGui::SameLine(left + layout.note_left);
    draw_note(row);
  } else {
    ImGui::SameLine(left + layout.control_left);
  }
  ImGui::SetNextItemWidth(layout.control_width);
  std::optional<Json> value = draw_control(row);
  if (!layout.is_stacked) {
    ImGui::SameLine(left + layout.note_left);
    ImGui::AlignTextToFramePadding();
    draw_note(row);
  }
  draw_reply(row, left + layout.control_left);
  return value;
}

std::optional<Json> VariablesPanel::draw_control(Row& row) {
  row.was_drawn = true;
  ImGui::PushID(row.spec.name.c_str());
  ImGui::PushID(row.generation);
  std::optional<Json> value;
  switch (control_of(row.spec)) {
    case VariableControl::kSwitch:
      value = draw_switch(row);
      break;
    case VariableControl::kChoice:
      value = draw_choice(row);
      break;
    case VariableControl::kSlider:
      value = draw_slider(row);
      break;
    case VariableControl::kNumber:
      value = draw_number(row);
      break;
    case VariableControl::kText:
      value = draw_text(row);
      break;
  }
  const ImVec2 top_left = ImGui::GetItemRectMin();
  const ImVec2 bottom_right = ImGui::GetItemRectMax();
  row.rect = ScreenRect{top_left.x, top_left.y, bottom_right.x, bottom_right.y};
  ImGui::PopID();
  ImGui::PopID();
  return value;
}

std::optional<Json> VariablesPanel::draw_switch(const Row& row) const {
  const Json shown = value_of(row);
  bool is_on = shown.is_boolean() && shown.get<bool>();
  if (ImGui::Checkbox(kControlId, &is_on)) {
    return Json(is_on);
  }
  return std::nullopt;
}

// The list is the spec's choices, so the choice picked is always one of them.
std::optional<Json> VariablesPanel::draw_choice(const Row& row) const {
  const Json shown = value_of(row);
  std::optional<Json> picked;
  if (ImGui::BeginCombo(kControlId, choice_text(shown).c_str())) {
    for (const Json& choice : *row.spec.choices) {
      const bool is_shown = choice == shown;
      if (ImGui::Selectable(choice_text(choice).c_str(), is_shown) && !is_shown) {
        picked = choice;
      }
    }
    ImGui::EndCombo();
  }
  return picked;
}

// A live slider sends while it is held, at most kMaxLiveSendsPerS times a second; every slider sends the value it
// is let go at, unless that value went out during the drag already.
std::optional<Json> VariablesPanel::draw_slider(Row& row) {
  const double min = *row.spec.min;
  const double max = *row.spec.max;
  const double step = step_of(row.spec);
  const int decimals = decimals_of(step);
  double value = number_or(value_of(row), min);
  const std::string format = slider_format(decimals);
  const bool is_changed = ImGui::SliderScalar(kControlId, ImGuiDataType_Double, &value, &min, &max, format.c_str());
  if (ImGui::IsItemActivated()) {
    row.drag_sent_value = nullptr;
  }
  const Json snapped = number_value(snap_to_step(value, min, max, step), decimals);
  if (ImGui::IsItemActive()) {
    row.is_editing = true;
    row.edit_value = snapped;
  }

  const bool is_released = ImGui::IsItemDeactivatedAfterEdit();
  const bool is_live_send = row.spec.is_live && is_changed && !is_released &&
                            now_s() - row.live_sent_s >= kLiveSendIntervalS && snapped != row.drag_sent_value;
  if (ImGui::IsItemDeactivated()) {
    row.is_editing = false;  // let go, with or without a change
  }
  if (is_live_send || (is_released && snapped != row.drag_sent_value)) {
    row.live_sent_s = now_s();
    row.drag_sent_value = snapped;
    return std::optional<Json>(snapped);
  }
  return std::nullopt;
}

// Sent on Enter or when the input loses focus. ImGui keeps the typed text while the input is active and gives the
// number on Enter or focus loss; edit_value keeps it for the frame that reports the input let go.
std::optional<Json> VariablesPanel::draw_number(Row& row) {
  double value = number_or(value_of(row), 0.0);
  if (ImGui::InputScalar(kControlId, ImGuiDataType_Double, &value, nullptr, nullptr, kNumberFormat) ||
      ImGui::IsItemActivated()) {
    row.edit_value = value;
  }
  if (ImGui::IsItemActive()) {
    row.is_editing = true;
  }
  if (ImGui::IsItemDeactivated()) {
    row.is_editing = false;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      return row.edit_value;
    }
  }
  return std::nullopt;
}

// As draw_number, for a string.
std::optional<Json> VariablesPanel::draw_text(Row& row) {
  if (!row.is_editing) {
    const Json shown = value_of(row);
    row.edit_text = shown.is_string() ? shown.get<std::string>() : std::string();
  }
  ImGui::InputText(kControlId, row.edit_text.data(), row.edit_text.capacity() + 1, ImGuiInputTextFlags_CallbackResize,
                   resize_text, &row.edit_text);
  if (ImGui::IsItemActive()) {
    row.is_editing = true;
    row.edit_value = row.edit_text;
  }
  if (ImGui::IsItemDeactivated()) {
    row.is_editing = false;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      return Json(row.edit_text);
    }
  }
  return std::nullopt;
}

void VariablesPanel::draw_note(const Row& row) const {
  const TrackedRequest* request = is_waiting(row) ? sender_.tracker().find(*row.request_id) : nullptr;
  if (request != nullptr && now_s() - request->sent_s >= kWaitingShownAfterS) {
    // A key has one owner, named on the section's bar, so the state is enough here.
    ImGui::TextDisabled("%s", std::string(state_text(request->replies.front().state)).c_str());
  } else if (!row.spec.is_live) {
    ImGui::TextDisabled("%s", kNotLiveTag);
    ImGui::SetItemTooltip("%s", kNotLiveTooltip);
  } else {
    ImGui::NewLine();  // ends the line the caller began with SameLine
  }
}

void VariablesPanel::draw_reply(const Row& row, float left) const {
  const std::string text = status_of(row);
  if (text.empty() || is_waiting(row)) {
    return;
  }
  const StatusLevel level = level_of(row);
  ImGui::SetCursorPosX(left);
  status_icon(level);
  if (level == StatusLevel::kFault) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::kFault);
  }
  ImGui::PushTextWrapPos(0.0F);  // a long reply wraps at the panel's edge
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopTextWrapPos();
  if (level == StatusLevel::kFault) {
    ImGui::PopStyleColor();
  }
}

}  // namespace ondos::control_station
