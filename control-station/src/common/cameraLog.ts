// Image log of the Camera tab (test E-T9): what the renderer and the main process agree on (main side: testLogFile.ts).
// One line per camera image the Camera tab shows.

// Environment variable that turns the log on: the path of the file the main process writes.
export const CAMERA_LOG_ENV = "ONDOS_CAMERA_LOG";

// The main process tells the renderer to log by adding this flag to the page URL.
export const CAMERA_LOG_QUERY_FLAG = "camera_log";

// Start of every console line that belongs to the image log; the rest of the line is one JSON object.
export const CAMERA_LOG_PREFIX = "camera_log ";

// One line of the log file.
export interface CameraLogLine {
  t_s: number; // wall-clock time the image was put on the page (epoch seconds)
  bytes: number; // size of the JPEG
}
