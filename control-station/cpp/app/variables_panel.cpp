#include "app/variables_panel.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <iostream>
#include <set>
#include <utility>

#include "app/variable_row.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

// IF-07 cs/variables/<key>: "while sliding for live variables (10 per second max)".
constexpr double kMaxLiveSendsPerS = 10.0;
constexpr double kLiveSendIntervalS = 1.0 / kMaxLiveSendsPerS;

constexpr std::string_view kSpecSuffix = "/variables_spec";
constexpr char kSectionTitlePrefix[] = "Variables for ";
constexpr char kTableId[] = "##variables";
constexpr char kControlId[] = "##value";
constexpr int kColumnCount = 4;
constexpr float kNameColumnWidthEm = 14.0F;  // room for the longest name of variables.json
constexpr float kNoteColumnWidthEm = 10.0F;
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
  for (const Row& row : old_rows) {
    const auto has_name = [&row](const msg::VariableSpecEntry& entry) { return entry.name == row.spec.name; };
    const bool is_kept = std::any_of(entries.begin(), entries.end(), has_name);
    if (!is_kept) {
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
      row.request_id.reset();
      row.is_unsent = false;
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
  row->logged_value = logged_value(row->spec, value);
  ui_log_.log_variable_value(key, name, ValueSetBy::kUser, row->logged_value);  // test E-T5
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
  std::vector<Change> changes;
  bool has_rows = false;
  for (auto& [key, rows] : sections_) {
    if (rows.empty()) {
      continue;  // IF-07: no spec, no sliders for that module
    }
    has_rows = true;
    draw_section(key, rows, changes);
  }
  if (!has_rows) {
    ImGui::TextDisabled("%s", kNoSpecsText);
  }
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

void VariablesPanel::log_shown_values(const std::string& key) {
  for (Row& row : sections_[key]) {
    if (row.is_editing) {
      continue;  // the person's value, logged when they let go (apply)
    }
    const Json shown = logged_value(row.spec, value_of(row));
    if (shown != row.logged_value) {
      row.logged_value = shown;
      ui_log_.log_variable_value(key, row.spec.name, ValueSetBy::kApp, shown);  // test E-T5
    }
  }
}

void VariablesPanel::draw_section(const std::string& key, std::vector<Row>& rows, std::vector<Change>& changes) {
  const std::string title = kSectionTitlePrefix + key;
  if (!ImGui::CollapsingHeader(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
    return;
  }
  ImGui::PushID(key.c_str());
  if (ImGui::BeginTable(kTableId, kColumnCount, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
    const float em = ImGui::GetFontSize();
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, kNameColumnWidthEm * em);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Note", ImGuiTableColumnFlags_WidthFixed, kNoteColumnWidthEm * em);
    ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch);
    for (Row& row : rows) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(row.spec.name.c_str());
      ImGui::TableNextColumn();
      if (std::optional<Json> value = draw_control(row)) {
        changes.push_back(Change{key, row.spec.name, std::move(*value)});
      }
      ImGui::TableNextColumn();
      draw_note(row);
      ImGui::TableNextColumn();
      ImGui::TextWrapped("%s", row.spec.description.c_str());
    }
    ImGui::EndTable();
  }
  ImGui::PopID();
}

std::optional<Json> VariablesPanel::draw_control(Row& row) {
  row.was_drawn = true;
  ImGui::PushID(row.spec.name.c_str());
  ImGui::PushID(row.generation);
  ImGui::SetNextItemWidth(-FLT_MIN);  // the whole column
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

// The "not live" tag and the reply to the row's latest change.
void VariablesPanel::draw_note(const Row& row) const {
  if (!row.spec.is_live) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", kNotLiveTag);
    ImGui::SetItemTooltip("%s", kNotLiveTooltip);
  }
  const std::string text = status_of(row);
  if (!text.empty()) {
    ImGui::TextWrapped("%s", text.c_str());
  }
}

}  // namespace ondos::control_station
