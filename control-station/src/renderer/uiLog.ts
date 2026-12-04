// Renderer side of the UI log (tests E-T2 to E-T5 and E-T16). Does nothing unless the main process switched it on.
import {
  UI_LOG_PREFIX, UI_LOG_QUERY_FLAG, type ButtonPanel, type UiLogLine, type VariableBuiltLogLine,
  type VariableValueLogLine,
} from "../common/uiLog";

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

// Called by VariablesTab each time it builds a row, or builds it again for a changed spec.
export function log_variable_built(line: Omit<VariableBuiltLogLine, "t_s" | "kind">): void {
  if (!is_ui_log_on) return;
  last_variable_value.delete(`${line.key}/${line.name}`); // the new row's value is logged again
  write_line({ t_s: now_s(), kind: "variable_built", ...line });
}

// Called by VariablesTab when it removes a row.
export function log_variable_removed(key: string, name: string): void {
  if (!is_ui_log_on) return;
  last_variable_value.delete(`${key}/${name}`);
  write_line({ t_s: now_s(), kind: "variable_removed", key, name });
}

// Each variable's last logged value line, so the app showing the same value again writes no line.
const last_variable_value = new Map<string, { by: string; value: VariableValueLogLine["value"] }>();

// Called by VariablesTab when the person changes a control ("user") and when the app shows a value ("app").
// The app shows every variable again on each spec message; that is logged only when the value changed. Every change
// by the person is logged.
export function log_variable_value(key: string, name: string, by: VariableValueLogLine["by"],
                                   value: VariableValueLogLine["value"]): void {
  if (!is_ui_log_on) return;
  const id = `${key}/${name}`;
  const last = last_variable_value.get(id);
  if (by === "app" && last !== undefined && last.by === "app" && last.value === value) return;
  last_variable_value.set(id, { by, value });
  write_line({ t_s: now_s(), kind: "variable_value", key, name, by, value });
}

// A tab as the tab bar shows it: the text of its button and the part of the window it opens.
export interface ShownTab {
  title: string;
  root: HTMLElement;
}

// Called once by app.ts when the window is built (E-T16).
export function log_layout(top_bar: HTMLElement, tabs: readonly ShownTab[]): void {
  if (!is_ui_log_on) return;
  write_line({
    t_s: now_s(),
    kind: "layout",
    top_bar: controls_in(top_bar),
    tabs: tabs.map((tab) => ({ title: tab.title, controls: controls_in(tab.root) })),
  });
}

// The controls inside an element, in the order they appear.
function controls_in(element: HTMLElement): string[] {
  return [...element.querySelectorAll<HTMLElement>("button, select, input")].map(describe_control);
}

function describe_control(control: HTMLElement): string {
  if (control instanceof HTMLButtonElement) return control.textContent?.trim() ?? "";
  if (control instanceof HTMLSelectElement) return "<select>";
  return `<input ${(control as HTMLInputElement).type}>`;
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
