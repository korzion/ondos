// Renderer side of the Camera image log (test E-T9). Does nothing unless the main process switched it on.
import { CAMERA_LOG_PREFIX, CAMERA_LOG_QUERY_FLAG, type CameraLogLine } from "../common/cameraLog";

const MS_PER_S = 1000;

const is_camera_log_on = new URLSearchParams(window.location.search).has(CAMERA_LOG_QUERY_FLAG);

export function log_camera_image(bytes: number): void {
  if (!is_camera_log_on) return;
  // Date.now() is on the same wall clock as Python's time.time() in the test.
  const line: CameraLogLine = { t_s: Date.now() / MS_PER_S, bytes };
  // console.info is the channel to the main process, not a debug print.
  console.info(CAMERA_LOG_PREFIX + JSON.stringify(line));
}
