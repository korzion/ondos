// Frame log of the 3D Twin (test E-T14): what the renderer and the main process agree on (main side: testLogFile.ts).
// One line per frame the Twin draws, with the send times of the messages it drew first, and a line with the
// refresh rate of the screen the window is on, written by the main process. The test computes the delays itself.

// Environment variable that turns the log on: the path of the file the main process writes.
export const TWIN_LOG_ENV = "ONDOS_TWIN_LOG";

// The main process tells the renderer to log by adding this flag to the page URL.
export const TWIN_LOG_QUERY_FLAG = "twin_log";

// Start of every console line that belongs to the frame log; the rest of the line is one JSON object.
export const TWIN_LOG_PREFIX = "twin_log ";

// One frame line of the log file, written by the renderer.
export interface TwinLogLine {
  t_s: number; // wall-clock time at the end of the frame (epoch seconds)
  drawn_s: number; // bus time (nowS) at the end of the frame, on the clock of the envelope timestamp_s
  sent_s: number[]; // envelope timestamp_s of each message this frame drew first; empty when no new message came
}

// The screen line of the log file, written by the main process when the window is shown and after it moved.
export interface TwinDisplayLine {
  t_s: number; // wall-clock time (epoch seconds)
  display_hz: number; // refresh rate of the screen the window is on, as Electron reports it (0 if unknown)
}
