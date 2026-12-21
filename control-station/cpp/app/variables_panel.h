// VariablesPanel (E.5, was VariablesTab): builds a control for every variable of every module's variables_spec and
// sends the person's changes on cs/variables/<key>, one change per message with a request_id (IF-07, PORTING.md bus
// fixes 2 and 3). Rows come from the specs alone (variable_row.h), so serial_port and camera_index, which left
// variables.json with fix 6, are never shown.
//
// What a row shows: the value in the module's spec, except while the person holds or types in its control (their
// value) and while the owner of the key has not given the last reply to the row's latest change (the value sent).
// After the last reply the row shows the spec again, with the reply under it unless it was a plain done.
//
// The look follows the design on #327: a section per key that folds, with the program that owns the key on its bar;
// a row with the name, the control and a short note; the description as the name's tooltip. The controls of every
// section line up. On a narrow panel the name stands above its control.
//
// The TypeScript VariablesTab (control-station/src/renderer/variablesTab.ts) is the specification; the guards it
// needed for retained cs/variables and for HTML controls are left out (listed in the PR of #329).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/command_sender.h"
#include "app/ui_log.h"
#include "app/widgets.h"
#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// Where a control was drawn, in ImGui screen coordinates (tests).
struct ScreenRect {
  float left = 0.0F;
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;
};

class VariablesPanel {
 public:
  // Subscribes to every <key>/variables_spec. Replayed specs are ignored: a replay must not change what the live
  // controls offer and send.
  VariablesPanel(Bus& bus, CommandSender& sender, UiLog& ui_log);
  ~VariablesPanel();
  VariablesPanel(const VariablesPanel&) = delete;
  VariablesPanel& operator=(const VariablesPanel&) = delete;
  VariablesPanel(VariablesPanel&&) = delete;
  VariablesPanel& operator=(VariablesPanel&&) = delete;

  // ---- E.5 methods
  // A new spec of a key: rows are added, removed, or built again where their layout changed. A variable the panel
  // cannot show is skipped and written to the log (E.8).
  void render(const std::string& key, const msg::VariablesSpec& spec);
  // Sends a change the person made, logged first (E-T5). A variable that has no row is not sent.
  void apply(const std::string& key, const std::string& name, const Json& value);

  // Not in the E.5 table (rule 9, noted on #329). Once per frame, before draw() and also while the panel is closed:
  // a row whose change got its last reply shows the spec again, a row whose control was not drawn in the last frame
  // (panel closed, section folded) is no longer edited, and every value a row shows that the person did not set is
  // logged (E-T5).
  void update();
  // Not in the E.5 table (rule 9, noted on #327): every panel of the ImGui app draws itself once per frame.
  void draw();

  // The controls at start, for the UI log's layout line (E-T16): none, the rows come later with the specs (as in the
  // TypeScript app; E-T5 checks them).
  [[nodiscard]] std::vector<std::string> controls() const;

  // ---- for the tests
  // The variables with a row, in the order of the key's spec; empty for a key without one.
  [[nodiscard]] std::vector<std::string> names(std::string_view key) const;
  // What the row's control shows; empty when the variable has no row.
  [[nodiscard]] std::optional<Json> shown_value(std::string_view key, std::string_view name) const;
  // The reply to the row's latest change with its program: empty before a change and after a plain done.
  [[nodiscard]] std::string status(std::string_view key, std::string_view name) const;
  // Where the row's control was last drawn; empty before it was drawn.
  [[nodiscard]] std::optional<ScreenRect> control_rect(std::string_view key, std::string_view name) const;

 private:
  struct Row {
    msg::VariableSpecEntry spec;
    int generation = 0;  // in the control's ImGui id: a row built again is a new control, so its old drag ends
    bool is_editing = false;  // the person holds the slider or types in the input
    bool was_drawn = false;   // its control was drawn since the last update()
    Json edit_value;          // the control's value while is_editing
    std::string edit_text;    // the text input's buffer
    std::optional<std::string> request_id;  // the latest change of this row
    Json sent_value;                        // what it sent
    bool is_unsent = false;                 // the latest change was not sent: the bus was not connected
    double live_sent_s = 0.0;               // when a live slider last sent during this drag
    Json drag_sent_value;                   // what it sent during this drag; null before the first send
    Json logged_value;  // the last value logged as shown by the app (E-T5); null: the next one is logged in any case
    std::optional<ScreenRect> rect;         // where the control was last drawn (tests)
  };

  // Where the parts of a row stand, the same for every section, so the controls line up. In pixels from the left edge
  // of the row.
  struct RowLayout {
    bool is_stacked = false;  // the name above its control: the panel is too narrow for both side by side
    float control_left = 0.0F;
    float control_width = 0.0F;
    float note_left = 0.0F;
  };

  // A change made in a frame, sent after the rows are drawn.
  struct Change {
    std::string key;
    std::string name;
    Json value;
  };

  void on_spec(const ReceivedMessage& received);
  // The variables of the spec the panel can show; the others are written to the log.
  static std::vector<msg::VariableSpecEntry> shown_variables(const std::string& key, const msg::VariablesSpec& spec);
  [[nodiscard]] const Row* find_row(std::string_view key, std::string_view name) const;
  [[nodiscard]] Row* find_row(std::string_view key, std::string_view name);
  [[nodiscard]] bool is_waiting(const Row& row) const;
  [[nodiscard]] Json value_of(const Row& row) const;
  [[nodiscard]] std::string status_of(const Row& row) const;
  [[nodiscard]] StatusLevel level_of(const Row& row) const;
  // The row's latest change no longer decides what it shows. The tracker drops it too: a long drag of a live slider
  // would otherwise push the waiting commands, the E-stop among them, out of it.
  void forget_change(Row& row);
  void log_shown_values(const std::string& key);

  // The layout for the panel's width of this frame.
  [[nodiscard]] RowLayout row_layout() const;
  void draw_section(const std::string& key, std::vector<Row>& rows, const RowLayout& layout,
                    std::vector<Change>& changes);
  // The name, the control with its note, and the reply under them; the value the person set in this frame, if any.
  std::optional<Json> draw_row(Row& row, const RowLayout& layout);
  // The row's control; the value the person set in this frame, if any.
  std::optional<Json> draw_control(Row& row);
  std::optional<Json> draw_switch(const Row& row) const;
  std::optional<Json> draw_choice(const Row& row) const;
  std::optional<Json> draw_slider(Row& row);
  std::optional<Json> draw_number(Row& row);
  std::optional<Json> draw_text(Row& row);
  // The short text beside the control: the reply the row waits for, or the "not live" tag.
  void draw_note(const Row& row) const;
  // The last reply to the row's latest change, unless it was a plain done.
  void draw_reply(const Row& row, float left) const;

  Bus& bus_;
  CommandSender& sender_;
  UiLog& ui_log_;
  SubscriptionId subscription_;
  std::map<std::string, std::vector<Row>, std::less<>> sections_;  // by key; the rows in the order of the spec
};

}  // namespace ondos::control_station
