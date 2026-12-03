// Electron main process: creates the app window and reads the recording files for replay.
// The bus, the tabs and all app logic live in the renderer (src/renderer/app.ts),
// which connects to the broker over WebSocket (IF-03).
import { app, BrowserWindow, Menu, screen } from "electron";
import { appendFileSync } from "node:fs";
import { join } from "node:path";
import { CAMERA_LOG_ENV, CAMERA_LOG_PREFIX, CAMERA_LOG_QUERY_FLAG } from "../common/cameraLog";
import { DRAW_LOG_ENV, DRAW_LOG_PREFIX, DRAW_LOG_QUERY_FLAG } from "../common/drawLog";
import { HEALTH_LOG_ENV, HEALTH_LOG_PREFIX, HEALTH_LOG_QUERY_FLAG } from "../common/healthLog";
import { TWIN_LOG_ENV, TWIN_LOG_PREFIX, TWIN_LOG_QUERY_FLAG, type TwinDisplayLine } from "../common/twinLog";
import { UI_LOG_ENV, UI_LOG_PREFIX, UI_LOG_QUERY_FLAG } from "../common/uiLog";
import { type TestLog, test_log_path, write_test_log } from "./testLogFile";
import { handle_recording_files } from "./recordingFiles";

const WINDOW_WIDTH = 1280;
const WINDOW_HEIGHT = 800;
const MS_PER_S = 1000;

// E-T1: the plots log their draw times. E-T6: the topic-health monitor logs its missing-data warnings.
// E-T2, E-T3 and E-T5 (UI log): the Start tab and the top bar log which buttons are enabled and every click; the
// Variables tab logs its rows and the values they show.
// E-T14: the 3D Twin logs its frames and the send times of the messages each frame drew.
// E-T9: the Camera tab logs the images it shows.
const TWIN_LOG: TestLog = { env: TWIN_LOG_ENV, query_flag: TWIN_LOG_QUERY_FLAG, prefix: TWIN_LOG_PREFIX };
const TEST_LOGS: readonly TestLog[] = [
  { env: DRAW_LOG_ENV, query_flag: DRAW_LOG_QUERY_FLAG, prefix: DRAW_LOG_PREFIX },
  { env: HEALTH_LOG_ENV, query_flag: HEALTH_LOG_QUERY_FLAG, prefix: HEALTH_LOG_PREFIX },
  { env: UI_LOG_ENV, query_flag: UI_LOG_QUERY_FLAG, prefix: UI_LOG_PREFIX },
  TWIN_LOG,
  { env: CAMERA_LOG_ENV, query_flag: CAMERA_LOG_QUERY_FLAG, prefix: CAMERA_LOG_PREFIX },
];

// Starts every test log whose environment variable is set; returns the URL flags that turn them on in the renderer.
function start_test_logs(window: BrowserWindow): Record<string, string> {
  const query: Record<string, string> = {};
  for (const log of TEST_LOGS) {
    const log_path = test_log_path(log);
    if (!log_path) continue;
    query[log.query_flag] = "1";
    write_test_log(window, log, log_path);
  }
  return query;
}

// E-T14 prints the refresh rate of the screen the window is on. Electron knows it and the renderer does not, so
// the main process adds it to the twin log when the window is shown and after the window was moved.
function log_display_frequency(window: BrowserWindow): void {
  const log_path = test_log_path(TWIN_LOG);
  if (!log_path) return;
  const write_line = (): void => {
    const display = screen.getDisplayMatching(window.getBounds());
    const line: TwinDisplayLine = { t_s: Date.now() / MS_PER_S, display_hz: display.displayFrequency };
    appendFileSync(log_path, JSON.stringify(line) + "\n");
  };
  window.once("ready-to-show", write_line);
  window.on("moved", write_line);
}

function create_window(): void {
  const window = new BrowserWindow({
    width: WINDOW_WIDTH,
    height: WINDOW_HEIGHT,
    minWidth: 960,
    minHeight: 600,
    title: "Ondos Control Station",
    show: false,
    webPreferences: {
      // The renderer is a plain web page: no Node APIs in it. The preload script gives it only
      // the recording files (#84).
      contextIsolation: true,
      nodeIntegration: false,
      sandbox: true,
      preload: join(__dirname, "../preload/preload.js"),
      // ASSUMPTION: not in the design document (rule 9, recorded in #89).
      // Keep the renderer's timers at full speed while the window is covered or minimized. Chromium otherwise
      // slows them, down to once a minute after 5 minutes: the MQTT keep-alive is then late, the broker drops the
      // connection and E-stop greys out with "Bus not connected" (E-R2), and the E-stop confirm timer and the
      // "No GameManager" check fire late (E.8).
      backgroundThrottling: false,
    },
  });

  window.once("ready-to-show", () => window.show());

  // Tests E-T1, E-T2, E-T3, E-T5, E-T6, E-T9 and E-T14: the renderer logs only when the page URL carries the flag.
  const query = start_test_logs(window);
  log_display_frequency(window); // after start_test_logs, which empties the log file

  // npm run dev: electron-vite serves the renderer and sets this URL (hot reload).
  // npm run build / packaged app: load the built file next to this one.
  const dev_server_url = process.env.ELECTRON_RENDERER_URL;
  if (dev_server_url) {
    const url = new URL(dev_server_url);
    Object.entries(query).forEach(([name, value]) => url.searchParams.set(name, value));
    void window.loadURL(url.toString());
  } else {
    void window.loadFile(join(__dirname, "../renderer/index.html"), { query });
  }
}

app.whenReady().then(() => {
  // The app has no use for Electron's default File/Edit/View menu. It stays in development
  // only, because its View menu gives reload (Ctrl+R) and the developer tools (Ctrl+Shift+I).
  if (app.isPackaged) {
    Menu.setApplicationMenu(null);
  }
  handle_recording_files();
  create_window();

  // macOS keeps the app running with no window; clicking the dock icon opens one again.
  app.on("activate", () => {
    if (BrowserWindow.getAllWindows().length === 0) create_window();
  });
});

// Windows and Linux: closing the last window quits the app.
// GameManager and the Recorder are separate processes and keep running (E-R5).
app.on("window-all-closed", () => {
  if (process.platform !== "darwin") app.quit();
});
