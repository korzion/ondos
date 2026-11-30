// Renderer side of the UI log (tests E-T2, E-T3 and E-T4). Does nothing unless the main process switched it on.
import { UI_LOG_PREFIX, UI_LOG_QUERY_FLAG, type ButtonPanel, type UiLogLine } from "../common/uiLog";

const MS_PER_S = 1000;

const is_ui_log_on = new URLSearchParams(window.location.search).has(UI_LOG_QUERY_FLAG);

// The enabled list each panel logged last, so a call that changes nothing writes no line.
const last_logged = new Map<ButtonPanel, string>();

export function log_buttons(panel: ButtonPanel, enabled: string[]): void {
  if (!is_ui_log_on) return;
  // StartTab updates its buttons on every game/state and plan/route message; only changes are logged.
  const key = enabled.join(",");
  if (last_logged.get(panel) === key) return;
  last_logged.set(panel, key);
  write_line({ t_s: now_s(), kind: "buttons", panel, enabled });
}

// Called in a button's click handler, before its command is sent. Every press counts, so nothing is skipped.
export function log_click(command: string): void {
  if (!is_ui_log_on) return;
  write_line({ t_s: now_s(), kind: "click", command });
}

// Each banner's last logged state, so a call that changes nothing writes no line.
const last_banner_state = new Map<string, boolean>();

// Called by TopBar.set_banner(), which runs up to 30 times a second (ball_not_visible on every ball message, the bus
// status every 250 ms): only a change is logged. The first call of every banner is logged, so its start is known.
export function log_banner(banner: string, is_on: boolean): void {
  if (!is_ui_log_on || last_banner_state.get(banner) === is_on) return;
  last_banner_state.set(banner, is_on);
  write_line({ t_s: now_s(), kind: "banner", banner, is_on });
}

// Date.now() reads the same wall clock as Python's time.time() in the test, but the two can differ by a few ms
// (seen in E-T4), so a test compares these times with each other only with a few ms to spare.
function now_s(): number {
  return Date.now() / MS_PER_S;
}

function write_line(line: UiLogLine): void {
  // console.info is the channel to the main process, not a debug print.
  console.info(UI_LOG_PREFIX + JSON.stringify(line));
}
