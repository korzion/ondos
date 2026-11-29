// Renderer side of the Twin frame log (test E-T14). Does nothing unless the main process switched it on.
import { TWIN_LOG_PREFIX, TWIN_LOG_QUERY_FLAG, type TwinLogLine } from "../common/twinLog";

const MS_PER_S = 1000;

const is_twin_log_on = new URLSearchParams(window.location.search).has(TWIN_LOG_QUERY_FLAG);

export function log_twin_frame(drawn_s: number, sent_s: number[]): void {
  if (!is_twin_log_on) return;
  // Date.now() is on the same wall clock as Python's time.time() in the test.
  const line: TwinLogLine = { t_s: Date.now() / MS_PER_S, drawn_s, sent_s };
  // console.info is the channel to the main process, not a debug print.
  console.info(TWIN_LOG_PREFIX + JSON.stringify(line));
}
