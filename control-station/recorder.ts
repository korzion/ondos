/** IF-09 game recorder. Runs independently from the Control Station UI. */
import { spawnSync } from "node:child_process";
import { mkdir, open, type FileHandle } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { Bus, nowS, type Message, type Payload } from "../shared/bus/bus";
import * as T from "../shared/topics";

const DEFAULT_RECORDING_FOLDER = "recordings";
const DEFAULT_RECORDING_TAIL_S = 2;
const IMAGE_TOPIC = T.VISION_IMAGE;
const TAIL_CHECK_MS = 50;

type GameStateMessage = Message & {
  game_id: string | null;
  maze_id: string | null;
  mode: string;
  state: string;
};

interface RecordingHeader {
  type: "header";
  format_version: number;
  game_id: string;
  maze_id: string;
  mode: string;
  start_time_s: number;
  git_commit: string | null;
}

interface RecordingLine {
  t_recv_s: number;
  topic: string;
  msg: Payload;
}

interface RecorderOptions {
  recordingFolder: string;
  recordingTailS: number;
  busUrl: string;
}

function recordingPatterns(): string[] {
  return [...new Set(T.TOPIC_TABLE
    .filter((entry) => entry.name !== IMAGE_TOPIC)
    .map((entry) => entry.name.replace(/\{[^}]+\}/g, "+")))];
}

function currentGitCommit(scriptFolder: string): string | null {
  const result = spawnSync("git", ["rev-parse", "HEAD"], { cwd: scriptFolder, encoding: "utf8" });
  return result.status === 0 ? result.stdout.trim() || null : null;
}

function parseArgs(argv: string[]): RecorderOptions {
  if (argv.length > 1) throw new Error("usage: npm run recorder -- [broker-url]");
  return {
    recordingFolder: DEFAULT_RECORDING_FOLDER,
    recordingTailS: DEFAULT_RECORDING_TAIL_S,
    busUrl: argv[0] ?? `mqtt://${T.BROKER_HOST}:${T.BROKER_TCP_PORT}`,
  };
}

export class Recorder {
  private readonly bus: Bus;
  private readonly gitCommit: string | null;
  private recordingFolder: string;
  private recordingTailS: number;
  private readonly retainedMessages = new Map<string, RecordingLine>();
  private readonly writtenRetainedMessageKeys = new Map<string, string>();
  private file: FileHandle | null = null;
  private activeGameId: string | null = null;
  private gameState: GameStateMessage | null = null;
  private setupDuringTail = false;
  private activeRecordingTailS = DEFAULT_RECORDING_TAIL_S;
  private tailStartedAtS: number | null = null;
  private tailTimer: NodeJS.Timeout | null = null;
  private operation = Promise.resolve();
  private stopping = false;

  constructor(options: RecorderOptions) {
    this.bus = new Bus("recorder", options.busUrl);
    this.gitCommit = currentGitCommit(path.dirname(fileURLToPath(import.meta.url)));
    this.recordingFolder = options.recordingFolder;
    this.recordingTailS = options.recordingTailS;
  }

  async start(): Promise<void> {
    for (const topic of recordingPatterns()) {
      this.bus.subscribe(topic, (receivedTopic, msg, tRecvS) => this.on_message(receivedTopic, msg, tRecvS));
    }
    await this.bus.connect();
    console.info(`recorder online; recordings: ${path.resolve(this.recordingFolder)}`);
  }

  async stop(): Promise<void> {
    if (this.stopping) return;
    this.stopping = true;
    if (this.tailTimer) clearInterval(this.tailTimer);
    await this.operation;
    await this.close_file();
    await this.bus.close();
  }

  on_message(topic: string, msg: Payload, t_recv_s: number): void {
    this.enqueue(() => this.processMessage(topic, msg, t_recv_s));
  }

  private enqueue(operation: () => Promise<void>): void {
    this.operation = this.operation.then(operation).catch((error: unknown) => this.fail(error));
  }

  private async processMessage(topic: string, msg: Payload, tRecvS: number): Promise<void> {
    this.updateRecordingSettings(topic, msg);
    if (topic !== IMAGE_TOPIC && T.topicInfo(topic).retained) {
      this.retainedMessages.set(topic, { t_recv_s: tRecvS, topic, msg });
    }
    if (topic === T.GAME_STATE && isMessage(msg)) {
      await this.onGameState(msg as GameStateMessage, tRecvS);
    }
    if (!this.file || this.setupDuringTail || topic === IMAGE_TOPIC) return;
    const line: RecordingLine = { t_recv_s: tRecvS, topic, msg };
    await this.writeLine(line);
  }

  private updateRecordingSettings(topic: string, msg: Payload): void {
    if (!isMessage(msg)) return;
    if (topic === T.variablesSpec("cs") && Array.isArray(msg.variables)) {
      for (const variable of msg.variables) {
        if (!isMessage(variable) || typeof variable.name !== "string") continue;
        this.applyRecordingSetting(variable.name, variable.value);
      }
      return;
    }
    if (topic === T.csVariables("cs")) {
      for (const [name, value] of Object.entries(msg)) this.applyRecordingSetting(name, value);
    }
  }

  private applyRecordingSetting(name: string, value: unknown): void {
    if (!T.VARIABLES.cs.includes(name)) return;
    if (name === "recording_folder" && typeof value === "string" && value.length > 0) {
      this.recordingFolder = value;
    }
    if (name === "recording_tail_s" && typeof value === "number" && Number.isFinite(value) && value >= 0) {
      this.recordingTailS = value;
    }
  }

  private async onGameState(msg: GameStateMessage, tRecvS: number): Promise<void> {
    if (msg.state === "setup") {
      if (this.file && this.tailStartedAtS === null) {
        await this.close_file();
      } else if (this.file) {
        this.setupDuringTail = true;
      }
      return;
    }
    if (msg.state === "ready" && msg.game_id && msg.game_id !== this.activeGameId) {
      await this.close_file();
      this.gameState = msg;
      await this.open_file(msg.game_id);
    }
    if (msg.game_id !== this.activeGameId || !this.file) return;

    if (msg.state === "playing") {
      this.setupDuringTail = false;
      this.cancelTail();
    } else if (msg.state === "finished" || msg.state === "e_stop") {
      this.startTail(tRecvS);
    } else {
      this.cancelTail();
    }
  }

  async open_file(game_id: string): Promise<void> {
    const recordingFolder = path.resolve(this.recordingFolder);
    await mkdir(recordingFolder, { recursive: true });
    const state = this.gameState;
    if (!state || state.game_id !== game_id) return;
    let suffix = 1;
    while (true) {
      const base = suffix === 1 ? game_id : `${game_id}-${suffix}`;
      const filename = path.join(recordingFolder, `${base}.jsonl`);
      try {
        this.file = await open(filename, "wx");
        this.activeGameId = game_id;
        this.setupDuringTail = false;
        this.activeRecordingTailS = this.recordingTailS;
        this.tailStartedAtS = null;
        const header: RecordingHeader = {
          type: "header",
          format_version: T.RECORDING_FORMAT_VERSION,
          game_id,
          maze_id: state.maze_id ?? "",
          mode: state.mode,
          start_time_s: nowS(),
          git_commit: this.gitCommit,
        };
        await this.writeJson(header);
        await this.writeInitialSnapshot(state.maze_id, header.start_time_s);
        this.bus.resubscribe();
        console.info(`recording ${filename}`);
        return;
      } catch (error) {
        if ((error as NodeJS.ErrnoException).code !== "EEXIST") throw error;
        suffix++;
      }
    }
  }

  private async writeInitialSnapshot(mazeId: string | null, receivedAtS: number): Promise<void> {
    const snapshots = [...this.retainedMessages.values()].filter((line) => {
      if (line.topic !== T.VISION_MAZE && line.topic !== T.PLAN_DISTANCE_MAP) return true;
      return isMessage(line.msg) && line.msg.maze_id === mazeId;
    });
    snapshots.sort((left, right) => {
      const rank = (topic: string) => topic === T.VISION_MAZE ? 0 : topic === T.PLAN_DISTANCE_MAP ? 1 : 2;
      return rank(left.topic) - rank(right.topic) || left.t_recv_s - right.t_recv_s;
    });
    for (const line of snapshots) {
      if (line.topic === T.GAME_STATE) continue;
      await this.writeLine({ ...line, t_recv_s: receivedAtS });
    }
  }

  private startTail(tRecvS: number): void {
    if (this.tailStartedAtS !== null) return;
    this.tailStartedAtS = tRecvS;
    this.tailTimer = setInterval(() => {
      if (this.tailStartedAtS === null || nowS() - this.tailStartedAtS < this.activeRecordingTailS) return;
      this.enqueue(() => this.close_file());
    }, TAIL_CHECK_MS);
  }

  private cancelTail(): void {
    this.tailStartedAtS = null;
    if (this.tailTimer) clearInterval(this.tailTimer);
    this.tailTimer = null;
  }

  private async writeLine(line: RecordingLine): Promise<void> {
    if (T.topicInfo(line.topic).retained) {
      const key = JSON.stringify(line.msg);
      if (this.writtenRetainedMessageKeys.get(line.topic) === key) return;
      this.writtenRetainedMessageKeys.set(line.topic, key);
    }
    await this.writeJson(line);
  }

  private async writeJson(value: RecordingHeader | RecordingLine): Promise<void> {
    if (!this.file) return;
    await this.file.writeFile(`${JSON.stringify(value)}\n`);
  }

  async close_file(): Promise<void> {
    this.cancelTail();
    const file = this.file;
    this.file = null;
    this.activeGameId = null;
    this.setupDuringTail = false;
    this.activeRecordingTailS = this.recordingTailS;
    this.gameState = null;
    this.writtenRetainedMessageKeys.clear();
    if (file) await file.close();
  }

  private async fail(error: unknown): Promise<void> {
    if (this.stopping) return;
    console.error("recorder stopped after a write or runtime error", error);
    this.stopping = true;
    try {
      await this.close_file();
    } catch (closeError) {
      console.error("recorder could not close its file", closeError);
    }
    await this.bus.close().catch(() => undefined);
    process.exitCode = 1;
    process.exit(1);
  }
}

function isMessage(msg: Payload): msg is Message {
  return typeof msg === "object" && !(msg instanceof Uint8Array) && msg !== null;
}

async function main(): Promise<void> {
  const recorder = new Recorder(parseArgs(process.argv.slice(2)));
  await recorder.start();
  let is_shutting_down = false;
  const shutdown = () => {
    if (is_shutting_down) return; // a repeated signal waits for the first shutdown to finish
    is_shutting_down = true;
    void recorder.stop().then(() => {
      process.exit(0);
    }).catch((error: unknown) => {
      console.error("recorder shutdown failed", error);
      process.exit(1);
    });
  };
  // process.on, not once: under npm run station the Recorder gets the stop signal twice (from the
  // terminal and from concurrently), and a second one with no listener would end Node before the
  // file is closed. shutdown() runs only once.
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);
  process.on("SIGBREAK", shutdown);
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  main().catch((error: unknown) => {
    console.error("recorder failed to start", error);
    process.exitCode = 1;
  });
}
