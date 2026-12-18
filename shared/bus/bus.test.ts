// npm test  (needs mosquitto on PATH; skipped otherwise)
import { test } from "node:test";
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { connect, createServer } from "node:net";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { Bus, ValidationError, validate, type Message, type Payload } from "./bus";
import { BROKER_TCP_PORT, BROKER_WS_PORT, GAME_STATE, VISION_BALL } from "../topics";

const hasMosquitto = spawnSync("mosquitto", ["-h"]).error === undefined;

function freePort(): Promise<number> {
  return new Promise((res) => {
    const s = createServer().listen(0, "127.0.0.1", () => {
      const p = (s.address() as { port: number }).port;
      s.close(() => res(p));
    });
  });
}
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

const BUS_DIR = dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = join(BUS_DIR, "..", "..");
const NETWORK_TIMEOUT_MS = 5000;
const POLL_PERIOD_MS = 50;

async function waitUntil(condition: () => boolean | Promise<boolean>, timeoutMs = NETWORK_TIMEOUT_MS): Promise<boolean> {
  for (let waited = 0; waited < timeoutMs && !(await condition()); waited += POLL_PERIOD_MS) {
    await sleep(POLL_PERIOD_MS);
  }
  return condition();
}

function canConnect(port: number): Promise<boolean> {
  return new Promise((res) => {
    const socket = connect(port, "127.0.0.1");
    socket.once("connect", () => socket.end(() => res(true)));
    socket.once("error", () => res(false));
  });
}

async function waitForPort(port: number): Promise<void> {
  assert.ok(await waitUntil(() => canConnect(port)), `mosquitto did not open port ${port}`);
}

/** The real station.conf with only the two listener ports replaced. The replacement must happen: a config that
 * kept 1883 would touch the broker of the user's station. */
function stationConfWithPorts(tcpPort: number, wsPort: number): string {
  let conf = readFileSync(join(BUS_DIR, "station.conf"), "utf-8");
  for (const [realPort, port] of [[BROKER_TCP_PORT, tcpPort], [BROKER_WS_PORT, wsPort]]) {
    assert.equal(conf.split(`listener ${realPort} `).length, 2, `station.conf has no single listener ${realPort}`);
    conf = conf.replace(`listener ${realPort} `, `listener ${port} `);
  }
  return conf;
}

/** On Linux a copy of mosquitto: Ubuntu's AppArmor profile is attached to /usr/sbin/mosquitto and lets that
 * program read configuration files only from /etc/mosquitto. */
function mosquittoExecutable(workDir: string): string {
  if (process.platform !== "linux") return "mosquitto";
  const copy = join(workDir, "mosquitto");
  copyFileSync(spawnSync("which", ["mosquitto"]).stdout.toString().trim(), copy); // keeps the permission to run it
  return copy;
}

const BALL = { x_mm: 1, y_mm: 2, vx_mm_s: 0, vy_mm_s: 0, is_visible: true, is_predicted: false,
  is_on_exit: false, frame_age_ms: 20, meas_x_mm: null, meas_y_mm: null };

test("validate accepts a good message and rejects a bad one", () => {
  validate(VISION_BALL, { timestamp_s: 1, seq: 0, version: 1, writer: "vision", ...BALL });
  assert.throws(() => validate(VISION_BALL, { timestamp_s: 1, seq: 0, version: 1, writer: "vision", x_mm: 1 }), ValidationError);
  assert.throws(() => validate("cs/variables/platform", { timestamp_s: 1, seq: 0, version: 1, writer: "cs_app", max_tilt: 3 }), ValidationError);
});

test("validate checks the request_id of a variable change and the reply to it", () => {
  const change = { timestamp_s: 1, seq: 0, version: 1, writer: "cs_app", max_tilt_deg: 20 };
  validate("cs/variables/platform", { ...change, request_id: "cs-app-7" });
  validate("cs/variables/platform", { ...change, request_id: null });
  assert.throws(() => validate("cs/variables/platform", { ...change, request_id: "cs_app-7" }), ValidationError);
  const reply = { timestamp_s: 1, seq: 0, version: 1, writer: "bridge", request_id: "cs-app-7", cmd: null };
  validate("sys/reply/bridge", { ...reply, result: "done", reason: "max_tilt_deg: 20 limited to 15" });
  assert.throws(() => validate("sys/reply/bridge", { ...reply, result: "failed", reason: null }), ValidationError);
});

test("connect fails cleanly when there is no broker", async () => {
  const bus = new Bus("vision", "mqtt://127.0.0.1:1");
  await assert.rejects(bus.connect(1000), /no broker/); // and the process can exit (no reconnect loop left)
});

test("publish / subscribe through mosquitto", { skip: !hasMosquitto }, async () => {
  const port = await freePort();
  // No config file: Ubuntu's AppArmor profile lets mosquitto read configs only from /etc/mosquitto.
  // Without one, mosquitto 2 runs in local-only mode (127.0.0.1, anonymous).
  const broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
  await sleep(500);
  try {
    const got: [string, Payload][] = [];
    const obs = new Bus("cs_app", `mqtt://127.0.0.1:${port}`);
    obs.subscribe("vision/ball", (t, m) => got.push([t, m]));
    obs.subscribe("sys/online/+", (t, m) => got.push([t, m]));
    await obs.connect();
    const gm = new Bus("game_manager", `mqtt://127.0.0.1:${port}`);
    await gm.connect();
    assert.throws(() => gm.publish(GAME_STATE, { state: "nope" }), ValidationError);
    const vision = new Bus("vision", `mqtt://127.0.0.1:${port}`, { validate: false });
    await vision.connect();
    vision.publish(VISION_BALL, BALL);
    vision.publishRaw(VISION_BALL, { ...vision.envelope(VISION_BALL), ...BALL, writer: "replay" });
    await sleep(300);
    await vision.close();
    await gm.close();
    await sleep(200);
    await obs.close();
    const balls = got.filter(([t]) => t === "vision/ball").map(([, m]) => m as Message);
    assert.equal(balls.length, 1); // the replay message is dropped
    assert.equal(balls[0].writer, "vision");
    assert.equal(balls[0].seq, 0);
    const online = got.filter(([t]) => t === "sys/online/vision").map(([, m]) => m);
    assert.deepEqual([online[0], online.at(-1)], [true, false]);
  } finally {
    broker.kill();
  }
});

test("unsubscribe removes one callback or the whole pattern", () => {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1"); // never connected: only the bookkeeping is tested
  const onA = () => {};
  const onB = () => {};
  bus.subscribe("vision/ball", onA);
  bus.subscribe("vision/ball", onB);
  assert.equal(bus.unsubscribe("vision/ball", onA), 1);
  assert.equal(bus.unsubscribe("vision/ball"), 1);
  assert.equal(bus.unsubscribe("vision/ball"), 0);
});

test("no messages arrive after unsubscribe", { skip: !hasMosquitto }, async () => {
  const port = await freePort();
  const broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
  await sleep(500);
  try {
    const got: Payload[] = [];
    const obs = new Bus("cs_app", `mqtt://127.0.0.1:${port}`);
    const onBall = (_t: string, m: Payload) => got.push(m);
    obs.subscribe("vision/ball", onBall);
    await obs.connect();
    const vision = new Bus("vision", `mqtt://127.0.0.1:${port}`);
    await vision.connect();
    vision.publish(VISION_BALL, BALL);
    await sleep(300);
    assert.equal(obs.unsubscribe("vision/ball", onBall), 1);
    await sleep(200);
    vision.publish(VISION_BALL, BALL);
    await sleep(300);
    await vision.close();
    await obs.close();
    assert.equal(got.length, 1);
  } finally {
    broker.kill();
  }
});

test("isConnected is false before connect", () => {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  assert.equal(bus.isConnected(), false);
});

test("isConnected follows the broker", { skip: !hasMosquitto }, async () => {
  const port = await freePort();
  let broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
  await sleep(500);
  const bus = new Bus("cs_app", `mqtt://127.0.0.1:${port}`);
  const waitFor = async (want: boolean) => {
    for (let i = 0; i < 100 && bus.isConnected() !== want; i++) await sleep(100);
    return bus.isConnected();
  };
  try {
    await bus.connect();
    assert.equal(bus.isConnected(), true);
    broker.kill();
    assert.equal(await waitFor(false), false); // connection dropped
    broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
    assert.equal(await waitFor(true), true); // automatic reconnect
    await bus.close();
    assert.equal(bus.isConnected(), false);
  } finally {
    broker.kill();
  }
});

const STATION_GAME_STATE = { state: "playing", mode: "ai", game_id: "20261204-140500", maze_id: "demo", elapsed_s: 1,
  cell: null, distance_to_exit_cells: null, progress_pct: 0, result: "none" };

/** vision publishes a topic of game_manager, then its own, not retained VISION_BALL. Both go over the same connection
 * in this order, so once VISION_BALL has arrived, a GAME_STATE that was allowed would have arrived too. Mosquitto
 * refuses a publish without telling the sender, so only what the observer receives proves anything. */
async function visionPublishesOnStation(url: string): Promise<string[]> {
  const topicsSeen: string[] = [];
  const observer = new Bus("cs_app", url);
  for (const pattern of [VISION_BALL, GAME_STATE]) observer.subscribe(pattern, (topic) => topicsSeen.push(topic));
  await observer.connect();
  const vision = new Bus("vision", url);
  await vision.connect();
  vision.publish(GAME_STATE, STATION_GAME_STATE);
  vision.publish(VISION_BALL, BALL);
  assert.ok(await waitUntil(() => topicsSeen.includes(VISION_BALL)), `${url}: its own topic did not arrive`);
  await vision.close();
  await observer.close();
  return topicsSeen;
}

test("station broker: a Bus may publish its own topics and no topic of another writer, over TCP and WebSocket",
  { skip: !hasMosquitto }, async () => {
    const workDir = mkdtempSync(join(tmpdir(), "ondos-station-"));
    const [tcpPort, wsPort] = await Promise.all([freePort(), freePort()]);
    const conf = join(workDir, "station.conf");
    writeFileSync(conf, stationConfWithPorts(tcpPort, wsPort));
    // Working directory = repository root, so that the real acl_file path is found.
    const broker = spawn(mosquittoExecutable(workDir), ["-c", conf], { cwd: REPO_ROOT, stdio: "ignore" });
    try {
      await waitForPort(tcpPort);
      await waitForPort(wsPort);
      for (const url of [`mqtt://127.0.0.1:${tcpPort}`, `ws://127.0.0.1:${wsPort}`]) {
        const topicsSeen = await visionPublishesOnStation(url);
        assert.ok(!topicsSeen.includes(GAME_STATE), `${url}: the topic of another writer arrived`);
      }
    } finally {
      broker.kill();
      rmSync(workDir, { recursive: true, force: true });
    }
  });
