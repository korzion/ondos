// UI log of the app (test E-T2): what the renderer and the main process agree on.
// One line each time the set of enabled buttons of a panel changes.

// Environment variable that turns the log on: the path of the file the main process writes.
export const UI_LOG_ENV = "ONDOS_UI_LOG";

// The main process tells the renderer to log by adding this flag to the page URL.
export const UI_LOG_QUERY_FLAG = "ui_log";

// Start of every console line that belongs to the UI log; the rest of the line is one JSON object.
export const UI_LOG_PREFIX = "ui_log ";

// The part of the window whose buttons a line describes: the game buttons of the Start tab, or the E-stop in the top bar.
export type ButtonPanel = "start_tab" | "top_bar";

// One line of the log file.
export interface UiLogLine {
  t_s: number; // wall-clock time of the change (epoch seconds)
  kind: "buttons";
  panel: ButtonPanel;
  enabled: string[]; // commands whose button is enabled, e.g. ["pause", "stop"]
}
