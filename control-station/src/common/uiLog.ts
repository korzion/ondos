// UI log of the app (tests E-T2 to E-T5 and E-T16): what the renderer and the main process agree on.
// One line each time the set of enabled buttons of a panel changes, one for every button press, one each time
// a banner of the top bar turns on or off, and one each time a row of the Variables tab is built or removed or
// its value changes. One line at start with the tabs and controls of the window.

// Environment variable that turns the log on: the path of the file the main process writes.
export const UI_LOG_ENV = "ONDOS_UI_LOG";

// The main process tells the renderer to log by adding this flag to the page URL.
export const UI_LOG_QUERY_FLAG = "ui_log";

// Start of every console line that belongs to the UI log; the rest of the line is one JSON object.
export const UI_LOG_PREFIX = "ui_log ";

// The part of the window whose buttons a line describes: the game buttons of the Start tab, or the E-stop in the top bar.
export type ButtonPanel = "start_tab" | "top_bar";

// A change of the enabled buttons of one panel (E-T2).
export interface ButtonsLogLine {
  t_s: number; // wall-clock time of the change (epoch seconds)
  kind: "buttons";
  panel: ButtonPanel;
  enabled: string[]; // commands whose button is enabled, e.g. ["pause", "stop"]
}

// A press of a button (E-T3), logged before its command is sent.
// ASSUMPTION: not in the design document (rule 9, recorded in #90): the test needs the click time to measure E-R2's
// 100 ms, and only the app knows it.
export interface ClickLogLine {
  t_s: number; // wall-clock time of the click (epoch seconds)
  kind: "click";
  command: string; // the command of the pressed button, e.g. "start", "e_stop"
}

// A banner of the top bar turned on or off (E-T4).
// ASSUMPTION: not in the design document (rule 9, recorded in #91): the test needs the time the "E-stop not
// confirmed" warning appears, and only the app knows it.
export interface BannerLogLine {
  t_s: number; // wall-clock time of the change (epoch seconds)
  kind: "banner";
  banner: string; // the banner's kind in TopBar, e.g. "e_stop_not_confirmed"
  is_on: boolean;
}

// The kinds of control VariablesTab builds for a variable (E-T5).
export type VariableControl = "switch" | "choice" | "slider" | "number" | "text";

// A row of the Variables tab was built, or built again because its spec changed (E-T5). Everything is read from
// the row as it is on screen, not from the spec it was built from.
// ASSUMPTION: not in the design document (rule 9, recorded in #92): the test needs to know which controls appeared
// and what they offer, and only the app knows it.
export interface VariableBuiltLogLine {
  t_s: number; // wall-clock time (epoch seconds)
  kind: "variable_built";
  key: string; // config key, e.g. "glove"
  name: string; // variable name, e.g. "vibration_intensity_pct"
  control: VariableControl;
  min: number | null; // slider and number input only
  max: number | null;
  step: number | null;
  choices: string[] | null; // the option texts of a choice
  is_live: boolean; // false when the row carries the "not live" tag
  description: string;
}

// The value a control of the Variables tab shows changed (E-T5): set by the person ("user", on the control's change
// event) or by the app ("app": the value the module reported, or the confirmed value put back).
// ASSUMPTION: not in the design document (rule 9, recorded in #92): the test needs the value on screen, which only
// the app knows.
export interface VariableValueLogLine {
  t_s: number; // wall-clock time (epoch seconds)
  kind: "variable_value";
  key: string;
  name: string;
  by: "user" | "app";
  value: number | boolean | string; // a choice is logged as its option text
}

// A row of the Variables tab was removed: its variable is no longer in the module's spec (E-T5).
// ASSUMPTION: not in the design document (rule 9, recorded in #92).
export interface VariableRemovedLogLine {
  t_s: number; // wall-clock time (epoch seconds)
  kind: "variable_removed";
  key: string;
  name: string;
}

// The tabs and controls of the window, once at start, before any bus message (E-T16). Read from the window's
// elements, shown or hidden (none is hidden at start): a button by its text, a choice list as "<select>", any
// other input as "<input TYPE>". Rows that
// VariablesTab builds later from a spec are not in it yet; E-T5 checks those.
// ASSUMPTION: not in the design document (rule 9, recorded in #103): E-R12 asks for the same tabs and controls on
// Windows and Linux, and only the app knows what it shows.
export interface LayoutLogLine {
  t_s: number; // wall-clock time (epoch seconds)
  kind: "layout";
  top_bar: string[]; // the controls of the top bar, e.g. ["E-STOP"]
  tabs: { title: string; controls: string[] }[]; // in the order of the tab bar
}

// One line of the log file.
export type UiLogLine = ButtonsLogLine | ClickLogLine | BannerLogLine | VariableBuiltLogLine
  | VariableValueLogLine | VariableRemovedLogLine | LayoutLogLine;
