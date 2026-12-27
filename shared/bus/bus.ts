// Shared bus helper for the TypeScript programs: GameManager, Recorder (Node.js, mqtt://127.0.0.1:1883)
// and the Control Station app UI (ws://127.0.0.1:9001). Same rules as shared/bus/bus.py (IF-03):
// - envelope: timestamp_s (wall clock at start + performance.now()), seq per topic, version, writer
// - QoS and retained flag from shared/interfaces/topics.json
// - schema check on publish and on receive; repeated QoS 1 deliveries dropped
// - writer = replay dropped unless subscribe(..., { acceptReplay: true })
// - sys/online/<program>: true on connect, false via MQTT Last Will
// - username = program, no password: the station broker (station.conf) lets only a topic's writer publish it
// - MQTT 5 with a subscription identifier per pattern (#357): the broker sends one copy of a message per matching
//   pattern (or one copy with several identifiers), and a copy reaches only the callbacks of its own patterns, so a
//   message that matches two patterns (vision/image and vision/#) reaches each callback once, also a JPEG, which has
//   no envelope for the repeat check; the repeat check is per subscription
// - a retained message reaches only the subscriptions that had no message of its topic since their (re)subscribe:
//   MQTT sends the retained messages of a pattern again when a second callback subscribes to it (as the C++ Bus)
//
//   const bus = new Bus("game_manager");
//   bus.subscribe(VISION_BALL, (topic, msg, tRecv) => { ... });
//   await bus.connect();
//   bus.publish(GAME_STATE, { state: "setup", ... });

import mqtt, { type IClientSubscribeOptions, type IPublishPacket, type ISubscriptionMap, type MqttClient } from "mqtt";
import Ajv2020, { type ValidateFunction } from "ajv/dist/2020.js";
import bundle from "../interfaces/schemas.bundle.json";
import {
  BROKER_HOST,
  BROKER_TCP_PORT,
  VARIABLES,
  WRITER_VALUES,
  sysOnline,
  topicInfo,
  type ConfigKey,
  type Writer,
} from "../topics";

export type Message = Record<string, unknown>;
export type Payload = Message | Uint8Array | boolean;
export type Callback = (topic: string, msg: Payload, tRecvS: number) => void;

// ------------------------------------------------------------------ clock
const T0_WALL_S = Date.now() / 1000;
const T0_PERF_MS = performance.now();
/** Laptop clock (IF-03). */
export function nowS(): number {
  return T0_WALL_S + (performance.now() - T0_PERF_MS) / 1000;
}
/** Age of a message from its envelope timestamp_s. */
export function ageS(msg: Message, now = nowS()): number {
  return now - (msg.timestamp_s as number);
}

// ------------------------------------------------------------------ validation
const ENVELOPE_FIELDS = ["timestamp_s", "seq", "version", "writer"];
const CS_VARIABLES_FIELDS = [...ENVELOPE_FIELDS, "request_id"]; // every other name is a variable
const ajv = new Ajv2020({ allErrors: false, allowUnionTypes: true });
ajv.addKeyword("x-interface");
for (const schema of Object.values((bundle as { schemas: Record<string, object> }).schemas)) ajv.addSchema(schema);
const validators = new Map<string, ValidateFunction>();

export class ValidationError extends Error {}

/** Throws ValidationError if msg is not a valid message for topic. */
export function validate(topic: string, msg: unknown): void {
  const info = topicInfo(topic);
  if (info.payload === "jpeg") {
    if (!(msg instanceof Uint8Array)) throw new ValidationError(`${topic}: payload must be JPEG bytes`);
    return;
  }
  if (info.payload === "bool") {
    if (typeof msg !== "boolean") throw new ValidationError(`${topic}: payload must be a bool`);
    return;
  }
  const id = `https://ondos.local/schemas/${info.schema}`;
  let v = validators.get(id);
  if (!v) {
    v = ajv.getSchema(id);
    if (!v) throw new ValidationError(`${topic}: schema ${info.schema} not found`);
    validators.set(id, v);
  }
  if (!v(msg)) {
    const e = v.errors?.[0];
    throw new ValidationError(`${topic}: ${e?.instancePath || "(root)"} ${e?.message ?? "invalid"}`);
  }
  const key = info.params.key as ConfigKey | undefined;
  if (key !== undefined) {
    const allowed = new Set(VARIABLES[key]);
    const m = msg as Message;
    const names = topic.startsWith("cs/variables/")
      ? Object.keys(m).filter((k) => !CS_VARIABLES_FIELDS.includes(k))
      : (m.variables as { name: string }[]).map((v) => v.name);
    const unknown = names.filter((n) => !allowed.has(n));
    if (unknown.length) throw new ValidationError(`${topic}: unknown variable(s) ${unknown.join(", ")} for key ${key}`);
  }
}

/** MQTT topic filter match with + and #. */
export function topicMatches(filter: string, topic: string): boolean {
  const f = filter.split("/");
  const t = topic.split("/");
  for (let i = 0; i < f.length; i++) {
    if (f[i] === "#") return true;
    if (i >= t.length || (f[i] !== "+" && f[i] !== t[i])) return false;
  }
  return f.length === t.length;
}

// ------------------------------------------------------------------ bus
interface Sub {
  pattern: string;
  cb: Callback;
  acceptReplay: boolean;
  topicsSeen: Set<string>; // delivered since the (re)subscribe; their retained message is old
}

/** The subscription identifiers of a copy, sorted, or null when it has none (a broker without MQTT 5). */
function subscriptionIds(packet: IPublishPacket): number[] | null {
  const ids = packet.properties?.subscriptionIdentifier;
  if (ids === undefined) return null;
  return (Array.isArray(ids) ? [...ids] : [ids]).sort((a, b) => a - b);
}

export class Bus {
  readonly program: Writer;
  readonly url: string;
  validateMessages: boolean;
  // Messages dropped by the receive checks. Counted per copy, so with a broker that sends one copy per pattern a bad
  // message counts once per matching pattern.
  rejected = 0;
  private client: MqttClient | null = null;
  private seq = new Map<string, number>();
  private subs: Sub[] = [];
  private subIds = new Map<string, number>(); // MQTT 5 subscription identifier of each pattern at the broker
  private nextSubId = 1;
  private seen = new Map<string, string[]>(); // per subscription identifier and topic

  constructor(program: Writer, url = `mqtt://${BROKER_HOST}:${BROKER_TCP_PORT}`, opts: { validate?: boolean } = {}) {
    if (!(WRITER_VALUES as readonly string[]).includes(program)) throw new Error(`unknown program ${program}`);
    this.program = program;
    this.url = url;
    this.validateMessages = opts.validate ?? true;
  }

  connect(timeoutMs = 5000): Promise<void> {
    return new Promise((resolve, reject) => {
      const client = mqtt.connect(this.url, {
        clientId: `ondos-${this.program}-${Math.random().toString(16).slice(2, 10)}`,
        username: this.program, // open brokers accept it; the station broker's ACL needs it
        protocolVersion: 5, // subscription identifiers (#357)
        clean: true, // a new session on every connect, as the MQTT 3.1.1 clean session before
        keepalive: 10,
        reconnectPeriod: 1000,
        will: { topic: sysOnline(this.program), payload: "false", qos: 1, retain: true },
      });
      this.client = client;
      const timer = setTimeout(() => {
        // Stop the reconnect loop, otherwise the process never exits (E.8 reconnects only after a first connect).
        client.end(true);
        this.client = null;
        reject(new Error(`no broker at ${this.url}`));
      }, timeoutMs);
      client.on("connect", () => {
        client.publish(sysOnline(this.program), "true", { qos: 1, retain: true });
        for (const s of this.subs) s.topicsSeen.clear(); // every subscription takes the retained messages again
        for (const [pattern, id] of this.subIds) this.subscribeAtBroker(pattern, id);
        clearTimeout(timer);
        resolve();
      });
      client.on("message", (topic, payload, packet) =>
        this.onMessage(topic, payload, packet.retain, subscriptionIds(packet)),
      );
    });
  }

  /** True while the broker connection is up. Becomes false as soon as the connection drops and true again after the automatic reconnect. */
  isConnected(): boolean {
    return this.client?.connected ?? false;
  }

  /** Clean shutdown: sys/online/<program> = false, then disconnect. */
  async close(): Promise<void> {
    const c = this.client;
    if (!c) return;
    await c.publishAsync(sysOnline(this.program), "false", { qos: 1, retain: true });
    await c.endAsync();
    this.client = null;
  }

  envelope(topic: string): Message {
    const info = topicInfo(topic);
    const seq = this.seq.get(topic) ?? 0;
    this.seq.set(topic, seq + 1);
    return { timestamp_s: nowS(), seq, version: info.version, writer: this.program };
  }

  /** Publish the topic's own fields; the envelope is added here. Returns what was sent. */
  publish(topic: string, fields: Payload): Payload {
    const info = topicInfo(topic);
    let msg: Payload = fields;
    if (info.payload === "json") {
      const overlap = ENVELOPE_FIELDS.filter((k) => k in (fields as Message));
      if (overlap.length) throw new Error(`${topic}: envelope fields ${overlap.join(", ")} are filled in by the bus helper`);
      msg = { ...this.envelope(topic), ...(fields as Message) };
    }
    this.publishRaw(topic, msg);
    return msg;
  }

  /** Publish a complete message as is. */
  publishRaw(topic: string, msg: Payload, retain?: boolean): void {
    if (!this.client) throw new Error("not connected");
    const info = topicInfo(topic);
    if (this.validateMessages) validate(topic, msg);
    const data = info.payload === "jpeg" ? (msg as Uint8Array) : JSON.stringify(msg);
    this.client.publish(topic, data as string, { qos: info.qos, retain: retain ?? info.retained });
  }

  /** callback(topic, msg, tRecvS). pattern may use MQTT wildcards. */
  subscribe(pattern: string, cb: Callback, opts: { acceptReplay?: boolean } = {}): void {
    this.subs.push({ pattern, cb, acceptReplay: opts.acceptReplay ?? false, topicsSeen: new Set() });
    let id = this.subIds.get(pattern);
    if (id === undefined) {
      id = this.nextSubId++;
      this.subIds.set(pattern, id);
    }
    // Also for a pattern that is subscribed already: the new callback gets the retained messages.
    this.subscribeAtBroker(pattern, id);
  }

  private subscribeAtBroker(pattern: string, id: number): void {
    const options: IClientSubscribeOptions = { qos: 1, properties: { subscriptionIdentifier: id } };
    // resubscribe: mqtt.js sends no SUBSCRIBE for a pattern it has subscribed already, so a second callback on it
    // would never get the retained messages (bus.py and the C++ Bus send it).
    const topics = { [pattern]: options } as ISubscriptionMap;
    topics.resubscribe = true;
    this.client?.subscribe(topics, options);
  }

  /**
   * Stop receiving a pattern. With cb, only that callback is removed; without it, every callback of the pattern.
   * The broker subscription ends when no callback is left for the pattern. Returns how many callbacks were removed.
   */
  unsubscribe(pattern: string, cb?: Callback): number {
    const before = this.subs.length;
    this.subs = this.subs.filter((s) => !(s.pattern === pattern && (cb === undefined || s.cb === cb)));
    const removed = before - this.subs.length;
    if (removed > 0 && !this.subs.some((s) => s.pattern === pattern)) {
      const id = this.subIds.get(pattern);
      this.subIds.delete(pattern); // a copy still on its way for it is dropped
      // The identifier is not used again, so its repeat lists go too.
      for (const slot of [...this.seen.keys()]) if (slot.startsWith(`${id}|`)) this.seen.delete(slot);
      this.client?.unsubscribe(pattern);
    }
    return removed;
  }

  /** Remove the retained message of a topic. */
  clearRetained(topic: string): void {
    this.client?.publish(topic, "", { qos: 1, retain: true });
  }

  /** Subscribe again to every pattern, so retained messages are delivered again (Recorder, IF-09). */
  resubscribe(): void {
    for (const s of this.subs) s.topicsSeen.clear();
    // Only a new SUBSCRIBE, no UNSUBSCRIBE before it: the broker sends the retained messages again on every
    // SUBSCRIBE, and without the gap between the two a retained message published meanwhile is not lost.
    for (const [pattern, id] of this.subIds) this.subscribeAtBroker(pattern, id);
  }

  private onMessage(topic: string, payload: Uint8Array, retained: boolean, ids: number[] | null): void {
    const tRecv = nowS();
    if (payload.length === 0) return; // a cleared retained topic
    let msg: Payload;
    try {
      const info = topicInfo(topic);
      msg = info.payload === "jpeg" ? payload : JSON.parse(new TextDecoder().decode(payload));
      if (this.validateMessages) validate(topic, msg);
    } catch (e) {
      this.rejected++;
      console.warn(`ondos bus: message on ${topic} dropped: ${(e as Error).message}`);
      return;
    }
    const isObj = typeof msg === "object" && !(msg instanceof Uint8Array);
    const isReplay = isObj && (msg as Message).writer === "replay";
    const patternById = new Map([...this.subIds].map(([pattern, id]) => [id, pattern] as const));
    if (ids !== null) {
      // A broker may send one copy per subscription or one copy with several identifiers (MQTT 5).
      ids = ids.filter((id) => patternById.has(id));
      if (ids.length === 0) return; // a copy for a pattern that was unsubscribed meanwhile
    }
    // Repeated QoS 1 deliveries are dropped per subscription: the copy for a second subscription is not a repeat.
    // Retained deliveries are never repeats; the subscriptions below decide who takes them.
    if (isObj && !retained) {
      const m = msg as Message;
      const fresh = (ids ?? [null]).filter((id) => !this.isRepeat(id, topic, m));
      if (fresh.length === 0) return;
      if (ids !== null) ids = fresh as number[];
    }
    // null: no identifier (a broker without MQTT 5): every pattern that matches, as with MQTT 3.1.1
    const patterns = ids !== null ? new Set(ids.map((id) => patternById.get(id)!)) : null;
    const targets: Callback[] = [];
    for (const s of this.subs) {
      if (isReplay && !s.acceptReplay) continue;
      if (patterns !== null ? !patterns.has(s.pattern) : !topicMatches(s.pattern, topic)) continue;
      const isNewTopic = !s.topicsSeen.has(topic);
      s.topicsSeen.add(topic);
      if (retained && !isNewTopic) continue; // this subscription has a message of the topic: the retained one is old
      targets.push(s.cb);
    }
    for (const cb of targets) {
      try {
        cb(topic, msg, tRecv);
      } catch (e) {
        console.error(`ondos bus: callback for ${topic} failed`, e);
      }
    }
  }

  private isRepeat(id: number | null, topic: string, m: Message): boolean {
    const slot = `${id ?? "-"}|${topic}`;
    const key = `${m.writer}|${m.seq}|${m.timestamp_s}`;
    const seen = this.seen.get(slot) ?? [];
    if (seen.includes(key)) return true;
    seen.push(key);
    if (seen.length > 32) seen.shift();
    this.seen.set(slot, seen);
    return false;
  }
}
