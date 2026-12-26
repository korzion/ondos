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
import {
  BROKER_TCP_PORT,
  BROKER_WS_PORT,
  GAME_STATE,
  VISION_BALL,
  VISION_IMAGE,
  VISION_MAZE,
  VISION_STATUS,
} from "../topics";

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

// ------------------------------------------------------------------ overlapping subscriptions (#357)
// Mosquitto sends one copy of a message per matching subscription; each copy must reach only the callbacks of its
// own pattern, so a message that matches two patterns reaches each callback once.

const SETTLE_MS = 300; // time for a second copy to arrive, if the broker sent one
const JPEG = new Uint8Array([0xff, 0xd8, 0xff, 0xe0, 1, 2, 3, 0xff, 0xd9]);
const EXAMPLES = (
  JSON.parse(readFileSync(join(REPO_ROOT, "shared", "interfaces", "examples", "messages.json"), "utf8")) as {
    examples: { topic: string; msg: Message }[];
  }
).examples;
const example = (topic: string): Message => {
  const found = EXAMPLES.find((e) => e.topic === topic);
  if (!found) throw new Error(`no example for ${topic}`);
  return found.msg;
};
const fieldsOf = (msg: Message): Message =>
  Object.fromEntries(Object.entries(msg).filter(([k]) => !["timestamp_s", "seq", "version", "writer"].includes(k)));

/** A broker on a port of its own, a vision bus and a cs_app bus with one callback per pattern. */
async function withOverlap(
  patterns: string[],
  run: (ctx: { vision: Bus; obs: Bus; got: Map<string, [string, Payload][]>; url: string }) => Promise<void>,
  opts: { retainedMaze?: boolean } = {},
): Promise<void> {
  const port = await freePort();
  const broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
  const url = `mqtt://127.0.0.1:${port}`;
  const vision = new Bus("vision", url);
  const obs = new Bus("cs_app", url);
  try {
    await waitForPort(port);
    await vision.connect();
    if (opts.retainedMaze) vision.publishRaw(VISION_MAZE, example(VISION_MAZE));
    const got = new Map<string, [string, Payload][]>(patterns.map((p) => [p, []]));
    for (const p of patterns) obs.subscribe(p, (t, m) => got.get(p)!.push([t, m]));
    await obs.connect();
    await run({ vision, obs, got, url });
  } finally {
    await obs.close().catch(() => {});
    await vision.close().catch(() => {});
    broker.kill();
  }
}

const ofTopic = (got: [string, Payload][], topic: string) => got.filter(([t]) => t === topic).map(([, m]) => m);

/** Publish vision/ball until a callback whose pattern matches it gets a new one. The broker handles the SUBSCRIBEs in
 * order, so once the last pattern is active, every earlier one is too. */
async function waitSubscribed(vision: Bus, got: [string, Payload][]): Promise<void> {
  const before = ofTopic(got, VISION_BALL).length;
  const arrived = async () => {
    vision.publish(VISION_BALL, BALL);
    return waitUntil(() => ofTopic(got, VISION_BALL).length > before, 200);
  };
  assert.ok(await waitUntil(arrived), "the subscriptions did not become active");
}

test("a JPEG matching two patterns reaches each callback once", { skip: !hasMosquitto }, async () => {
  await withOverlap([VISION_IMAGE, "vision/#"], async ({ vision, got }) => {
    await waitSubscribed(vision, got.get("vision/#")!);
    for (let i = 0; i < 3; i++) vision.publish(VISION_IMAGE, new Uint8Array([...JPEG, i]));
    const both = () => [VISION_IMAGE, "vision/#"].every((p) => ofTopic(got.get(p)!, VISION_IMAGE).length >= 3);
    assert.ok(await waitUntil(both));
    await sleep(SETTLE_MS);
    for (const p of [VISION_IMAGE, "vision/#"]) {
      assert.deepEqual(
        ofTopic(got.get(p)!, VISION_IMAGE).map((m) => Array.from(m as Uint8Array).at(-1)),
        [0, 1, 2],
        p,
      );
    }
  });
});

test("partly overlapping patterns each get a JPEG once", { skip: !hasMosquitto }, async () => {
  // Neither pattern covers the other, but both match vision/image.
  await withOverlap(["+/image", "vision/+"], async ({ vision, got }) => {
    await waitSubscribed(vision, got.get("vision/+")!);
    vision.publish(VISION_IMAGE, JPEG);
    assert.ok(await waitUntil(() => ["+/image", "vision/+"].every((p) => ofTopic(got.get(p)!, VISION_IMAGE).length > 0)));
    await sleep(SETTLE_MS);
    for (const p of ["+/image", "vision/+"]) assert.equal(ofTopic(got.get(p)!, VISION_IMAGE).length, 1, p);
  });
});

test("a JSON message matching two patterns reaches each callback once", { skip: !hasMosquitto }, async () => {
  // The second copy is for the other pattern, so the repeat check must not drop it.
  await withOverlap([VISION_STATUS, "vision/#"], async ({ vision, got }) => {
    await waitSubscribed(vision, got.get("vision/#")!);
    const sent = [0, 1, 2].map(() => vision.publish(VISION_STATUS, fieldsOf(example(VISION_STATUS))) as Message);
    const both = () => [VISION_STATUS, "vision/#"].every((p) => ofTopic(got.get(p)!, VISION_STATUS).length >= 3);
    assert.ok(await waitUntil(both));
    await sleep(SETTLE_MS);
    for (const p of [VISION_STATUS, "vision/#"]) {
      assert.deepEqual(ofTopic(got.get(p)!, VISION_STATUS).map((m) => (m as Message).seq), sent.map((m) => m.seq), p);
    }
  });
});

test("the retained message for a new pattern reaches only the new callback", { skip: !hasMosquitto }, async () => {
  await withOverlap(["vision/#"], async ({ obs, got }) => {
    assert.ok(await waitUntil(() => ofTopic(got.get("vision/#")!, VISION_MAZE).length > 0));
    const added: Payload[] = [];
    obs.subscribe(VISION_MAZE, (_t, m) => added.push(m));
    assert.ok(await waitUntil(() => added.length > 0));
    await sleep(SETTLE_MS);
    assert.equal(added.length, 1);
    assert.equal(ofTopic(got.get("vision/#")!, VISION_MAZE).length, 1); // not again for the older pattern
  }, { retainedMaze: true });
});

test("a second callback on a pattern takes the retained message and the first does not again",
  { skip: !hasMosquitto }, async () => {
    await withOverlap([VISION_MAZE], async ({ obs, got }) => {
      assert.ok(await waitUntil(() => got.get(VISION_MAZE)!.length > 0));
      const second: Payload[] = [];
      obs.subscribe(VISION_MAZE, (_t, m) => second.push(m));
      assert.ok(await waitUntil(() => second.length > 0));
      await sleep(SETTLE_MS);
      assert.equal(second.length, 1);
      assert.equal(got.get(VISION_MAZE)!.length, 1);
    }, { retainedMaze: true });
  });

test("resubscribe delivers the retained messages again to every callback", { skip: !hasMosquitto }, async () => {
  await withOverlap([VISION_MAZE, "vision/#"], async ({ obs, got }) => {
    const counts = () => [VISION_MAZE, "vision/#"].map((p) => ofTopic(got.get(p)!, VISION_MAZE).length);
    assert.ok(await waitUntil(() => counts().every((n) => n === 1)));
    obs.resubscribe(); // the Recorder does this at the start of a recording (IF-09)
    assert.ok(await waitUntil(() => counts().every((n) => n === 2)));
    await sleep(SETTLE_MS);
    assert.deepEqual(counts(), [2, 2]);
  }, { retainedMaze: true });
});

test("after unsubscribe the other pattern still gets each message once", { skip: !hasMosquitto }, async () => {
  await withOverlap([VISION_IMAGE, "vision/#"], async ({ vision, obs, got }) => {
    await waitSubscribed(vision, got.get("vision/#")!);
    assert.equal(obs.unsubscribe(VISION_IMAGE), 1);
    vision.publish(VISION_IMAGE, JPEG);
    assert.ok(await waitUntil(() => ofTopic(got.get("vision/#")!, VISION_IMAGE).length > 0));
    await sleep(SETTLE_MS);
    assert.equal(ofTopic(got.get("vision/#")!, VISION_IMAGE).length, 1);
    assert.equal(ofTopic(got.get(VISION_IMAGE)!, VISION_IMAGE).length, 0);
  });
});

test("after a reconnect each callback still gets a JPEG once", { skip: !hasMosquitto }, async () => {
  const port = await freePort();
  let broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" });
  const url = `mqtt://127.0.0.1:${port}`;
  const vision = new Bus("vision", url);
  const obs = new Bus("cs_app", url);
  const patterns = [VISION_IMAGE, "vision/#"];
  const got = new Map<string, [string, Payload][]>(patterns.map((p) => [p, []]));
  try {
    await waitForPort(port);
    await vision.connect();
    for (const p of patterns) obs.subscribe(p, (t, m) => got.get(p)!.push([t, m]));
    await obs.connect();
    await waitSubscribed(vision, got.get("vision/#")!);
    broker.kill();
    await new Promise((resolve) => broker.once("exit", resolve));
    broker = spawn("mosquitto", ["-p", String(port)], { stdio: "ignore" }); // both buses reconnect and subscribe again
    await waitForPort(port);
    await waitSubscribed(vision, got.get("vision/#")!);
    const before = patterns.map((p) => ofTopic(got.get(p)!, VISION_IMAGE).length);
    vision.publish(VISION_IMAGE, JPEG);
    const added = () => patterns.map((p, i) => ofTopic(got.get(p)!, VISION_IMAGE).length - before[i]);
    assert.ok(await waitUntil(() => added().every((n) => n > 0)));
    await sleep(SETTLE_MS);
    assert.deepEqual(added(), [1, 1]);
  } finally {
    await obs.close().catch(() => {});
    await vision.close().catch(() => {});
    broker.kill();
  }
});

// One copy with several identifiers: MQTT 5 allows it, Mosquitto sends a copy per subscription instead, so these
// tests hand the copy to the Bus directly, with no broker.

type CopyHandler = { onMessage(topic: string, payload: Uint8Array, retained: boolean, ids: number[] | null): void };

/** Subscriptions get the identifiers 1, 2, 3, ... in the order of the patterns. */
function unconnectedObserver(patterns: string[]): { deliver: CopyHandler["onMessage"]; counts: () => number[] } {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  const got = patterns.map(() => 0);
  patterns.forEach((p, i) => bus.subscribe(p, () => got[i]++));
  const handler = bus as unknown as CopyHandler;
  return { deliver: (...args) => handler.onMessage(...args), counts: () => [...got] };
}

const ballBytes = () => new TextEncoder().encode(JSON.stringify(example(VISION_BALL)));

test("one copy with several identifiers reaches the callbacks of each of them once", () => {
  const { deliver, counts } = unconnectedObserver([VISION_BALL, "vision/#", "+/image"]);
  deliver(VISION_BALL, ballBytes(), false, [1, 2]);
  assert.deepEqual(counts(), [1, 1, 0]);
  deliver(VISION_BALL, ballBytes(), false, [1, 2]); // a QoS 1 redelivery of the same copy
  assert.deepEqual(counts(), [1, 1, 0]);
});

test("the repeat check is per subscription", () => {
  const { deliver, counts } = unconnectedObserver([VISION_BALL, "vision/#"]);
  deliver(VISION_BALL, ballBytes(), false, [1]);
  deliver(VISION_BALL, ballBytes(), false, [2]); // the copy for the second subscription
  deliver(VISION_BALL, ballBytes(), false, [1, 2]); // a redelivery for both
  assert.deepEqual(counts(), [1, 1]);
});

test("a copy for an unsubscribed pattern reaches nobody", () => {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  const got = [0, 0];
  bus.subscribe(VISION_BALL, () => got[0]++);
  bus.subscribe("vision/#", () => got[1]++);
  assert.equal(bus.unsubscribe("vision/#"), 1);
  (bus as unknown as CopyHandler).onMessage(VISION_BALL, ballBytes(), false, [2]);
  assert.deepEqual(got, [0, 0]);
});

test("a replay copy reaches only the overlapping pattern that accepts replay", () => {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  const got = [0, 0];
  bus.subscribe(VISION_BALL, () => got[0]++); // identifier 1, no replay
  bus.subscribe("vision/#", () => got[1]++, { acceptReplay: true }); // identifier 2
  const replay = new TextEncoder().encode(JSON.stringify({ ...example(VISION_BALL), writer: "replay" }));
  (bus as unknown as CopyHandler).onMessage(VISION_BALL, replay, false, [1]);
  (bus as unknown as CopyHandler).onMessage(VISION_BALL, replay, false, [2]);
  assert.deepEqual(got, [0, 1]);
});

test("unsubscribe removes the repeat lists of the pattern", () => {
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  bus.subscribe(VISION_BALL, () => {});
  bus.subscribe("vision/#", () => {});
  (bus as unknown as CopyHandler).onMessage(VISION_BALL, ballBytes(), false, [1, 2]);
  const seen = (bus as unknown as { seen: Map<string, string[]> }).seen;
  assert.deepEqual([...seen.keys()].sort(), [`1|${VISION_BALL}`, `2|${VISION_BALL}`]);
  bus.unsubscribe("vision/#");
  assert.deepEqual([...seen.keys()], [`1|${VISION_BALL}`]);
});

test("resubscribe sends only a SUBSCRIBE for each pattern", () => {
  // With an UNSUBSCRIBE first, a retained message published in the gap could be lost (review of #414).
  const bus = new Bus("cs_app", "mqtt://127.0.0.1:1");
  bus.subscribe(VISION_BALL, () => {});
  bus.subscribe("vision/#", () => {});
  const sent: string[] = [];
  const patternsOf = (topics: Record<string, unknown>) => Object.keys(topics).filter((k) => k !== "resubscribe");
  (bus as unknown as { client: unknown }).client = {
    subscribe: (topics: Record<string, unknown>) => sent.push(`subscribe ${patternsOf(topics)}`),
    unsubscribe: (pattern: string) => sent.push(`unsubscribe ${pattern}`),
  };
  bus.resubscribe();
  assert.deepEqual(sent, [`subscribe ${VISION_BALL}`, "subscribe vision/#"]);
});
