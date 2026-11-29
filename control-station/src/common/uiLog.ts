// UI log of the app (tests E-T2, E-T3 and E-T4): what the renderer and the main process agree on.
// One line each time the set of enabled buttons of a panel changes, one for every button press, and one each time
// a banner of the top bar turns on or off.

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

// One line of the log file.
export type UiLogLine = ButtonsLogLine | ClickLogLine | BannerLogLine;
