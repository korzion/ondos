"""Command narrator: what the Auto Controller answers, in readable lines, for the Dec 4 demo (D.9).

mosquitto_sub cannot show the demo: every ball sample gets its own command and ai/status comes 10 times a second,
so the line that matters scrolls away. This tool pairs each ball sample (vision/ball) with its command through
ball_seq and sums up the samples that were answered one after the other, or not answered, in one line:

    14:05:01.212  INPUT -> game/state       playing | mode ai | maze demo
    14:05:01.350   AUTO -> ai/status        ball_lost -> active | controller ai | model ppo-20261201-2
    14:05:09.734   AUTO -> ai/target_tilt   156 ball samples (seq 4001..4156), all answered | largest tilt 4.00 deg

With --each it prints one line for every ball sample instead. That fits a sequence where every sample is its own
case, such as the input of D-T4 (run the test in another terminal while this tool listens):

    14:07:31.512   AUTO -> control/target_tilt   seq 102 answered | tilt x -0.10, y 1.40 deg, limit 10.0
    14:07:32.713   AUTO -> no command            seq 105 not answered | ai/status e_stop

INPUT is what the played sequence sends, AUTO is what the Auto Controller answers. The reason of a sample without a
command is the ai/status shortly after the sample and its plan/route were both there, which is the moment the Auto
Controller decides. Replayed messages (writer "replay") are not for the Auto Controller: a replayed ball sample is
shown as not answered, the rest is ignored. A message that does not pass its schema is printed with the reason.

It only listens. It publishes nothing, not even sys/online, so it never stands in for a program: that is why it
uses paho directly instead of shared.bus.Bus, which announces itself as one of the programs.

From the repository root, with the venv active and the broker running:

    python auto-controller/tools/command_narrator.py [--each] [--host HOST] [--port PORT]

Stop with Ctrl+C.
"""
from __future__ import annotations

import argparse
import collections
import json
import sys
import time
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT))  # so `import shared` works when started from any folder

import paho.mqtt.client as mqtt  # noqa: E402

from shared import topics as T  # noqa: E402
from shared.interfaces import ValidationError, validate  # noqa: E402

PLATFORM_SPEC = T.variables_spec("platform")
ONLINE = T.sys_online("auto_controller")
MAX_TILT_NAME = "max_tilt_deg"  # name from shared/interfaces/variables.json
INPUT, AUTO, BAD = "INPUT", "AUTO", "!!"  # who a line is about
NO_COMMAND = "no command"  # stands in the topic column for ball samples that got no command
NO_VALUE = "-"
REPLAY_WRITER = "replay"
REPLAYED_SAMPLE = "replayed sample"  # the reason of a ball sample that a replay wrote
NO_STATUS = f"no {T.AI_STATUS} yet"  # the reason of a sample decided before the first ai/status
# The Auto Controller decides on a ball sample when the sample and its plan/route are both there, and reports a
# changed ai/status at once. Measured on D-T4: 20 to 80 ms after that moment the latest ai/status is the decision
# on every case; earlier it can still be the one before, later the input of a slow sequence has gone stale.
STATUS_DELAY_S = 0.05
STATUS_PERIOD_S = 0.1  # ai/status comes at 10 Hz: a sample that gets no route is reported on within this time
ANSWER_WAIT_S = 0.3  # no command this long after the decision: the sample counts as not answered
ROUTE_WAIT_S = 0.5  # a sample without a route waits this long for it before it counts as not answered
# No ball sample for this long: the input has stopped and the open run is summed up. Longer than the longest pause
# between two ball samples in the D-T4 input (about 1 s), so that sequence is counted as one.
QUIET_S = 1.5
MAX_EARLY_ROUTES = 64  # how many routes that came before their ball sample are remembered
LIMIT_TOLERANCE_DEG = 1e-6
TICK_S = 0.05  # how often the waiting samples are looked at when no message comes
RECONNECT_WAIT_S = 1.0
TOPIC_WIDTH = len(ONLINE)  # the longest followed topic, so the texts line up

Line = tuple[str, str, str]  # (who, topic, text)


@dataclass
class _Sample:
    """One ball sample, the moment the Auto Controller decided on it and the command that answered it."""
    seq: int
    ball_at_s: float
    decided_at_s: float | None  # when the sample and its route were both there; None while the route is missing
    reason: str | None = None  # why there is no command; fixed shortly after the decision
    topic: str | None = None  # the command topic it was answered on
    tilt_x_deg: float = 0.0
    tilt_y_deg: float = 0.0

    def largest_tilt_deg(self) -> float:
        return max(abs(self.tilt_x_deg), abs(self.tilt_y_deg))

    def reason_known_at_s(self) -> float:
        if self.decided_at_s is None:
            return self.ball_at_s + STATUS_PERIOD_S
        return self.decided_at_s + STATUS_DELAY_S

    def not_answered_at_s(self) -> float:
        if self.decided_at_s is None:
            return self.ball_at_s + ROUTE_WAIT_S
        return self.decided_at_s + ANSWER_WAIT_S


class CommandNarrator:
    """Turns bus messages into lines. Knows nothing of MQTT and gets the time from outside, so it is tested
    without a broker."""

    def __init__(self, each_sample: bool = False) -> None:
        self._each_sample = each_sample
        self._last: dict[str, tuple[str, ...]] = {}  # topic -> what was printed last
        self._limit_deg: float | None = None  # max_tilt_deg in use on the platform
        self._status: str | None = None  # the latest ai/status
        # Samples that still wait for their command, and the lines that came after them, in the order of arrival:
        # a line is printed only after the samples before it, so the screen keeps the order of the bus.
        self._waiting: collections.deque[_Sample | Line] = collections.deque()
        self._samples: dict[int, _Sample] = {}  # the waiting samples by ball seq
        self._early_routes: collections.deque[int] = collections.deque(maxlen=MAX_EARLY_ROUTES)  # their ball seqs
        self._run: list[_Sample] = []  # the samples printed last, all answered on the same topic or all not answered
        self._last_ball_at_s = 0.0
        self._sample_count = self._answered_count = 0  # since the input started
        self._handlers = {
            T.VISION_BALL: self._on_ball,
            T.PLAN_ROUTE: self._on_route,
            T.AI_TARGET_TILT: self._on_command,
            T.CONTROL_TARGET_TILT: self._on_command,
            T.AI_STATUS: self._on_status,
            T.GAME_STATE: self._on_game_state,
            PLATFORM_SPEC: self._on_platform_spec,
            ONLINE: self._on_online,
        }

    def topics(self) -> list[str]:
        """Every topic the narrator follows."""
        return list(self._handlers)

    def message(self, topic: str, payload: bytes, now_s: float) -> list[Line]:
        """The lines that are ready after one received message (none for most messages)."""
        self._fix_reasons(now_s)  # before this message can change the status
        try:
            msg = json.loads(payload)
            validate(topic, msg)
        except (ValueError, ValidationError) as error:
            self._waiting.append((BAD, topic, f"bad message: {_first_line(error)}"))
            return self._ready_lines(now_s)
        is_replayed = topic != ONLINE and msg["writer"] == REPLAY_WRITER
        if not is_replayed:
            self._handlers[topic](topic, msg, now_s)
        elif topic == T.VISION_BALL:
            self._add_sample(_Sample(msg["seq"], now_s, decided_at_s=now_s, reason=REPLAYED_SAMPLE))
        return self._ready_lines(now_s)

    def tick(self, now_s: float) -> list[Line]:
        """The lines that time alone makes ready: samples that stayed without a command, an input that stopped."""
        self._fix_reasons(now_s)
        return self._ready_lines(now_s)

    def _fix_reasons(self, now_s: float) -> None:
        """Gives every waiting sample whose reason is known by now the latest ai/status as its reason."""
        for sample in self._waiting:  # not self._samples: a seq that came twice has two samples waiting
            if isinstance(sample, _Sample) and sample.reason is None and now_s >= sample.reason_known_at_s():
                sample.reason = NO_STATUS if self._status is None else f"{T.AI_STATUS} {self._status}"

    def _on_ball(self, topic: str, msg: dict, now_s: float) -> None:
        seq = msg["seq"]
        has_route = seq in self._early_routes
        if has_route:
            self._early_routes.remove(seq)
        self._add_sample(_Sample(seq, now_s, decided_at_s=now_s if has_route else None))

    def _add_sample(self, sample: _Sample) -> None:
        self._waiting.append(sample)
        self._samples[sample.seq] = sample
        self._last_ball_at_s = sample.ball_at_s

    def _on_route(self, topic: str, msg: dict, now_s: float) -> None:
        sample = self._samples.get(msg["ball_seq"])
        if sample is None:
            self._early_routes.append(msg["ball_seq"])
        elif sample.decided_at_s is None:
            sample.decided_at_s, sample.reason = now_s, None

    def _on_status(self, topic: str, msg: dict, now_s: float) -> None:
        self._status = msg["status"]
        if self._each_sample:
            return  # every sample line carries its own status
        details = [f"controller {msg['active_controller']}"]
        if msg["model_version"]:
            details.append(f"model {msg['model_version']}")
        self._print_on_change(AUTO, topic, msg["status"], *details)

    def _on_online(self, topic: str, is_online: bool, now_s: float) -> None:
        self._print_on_change(AUTO, topic, "online" if is_online else "OFFLINE")

    def _on_game_state(self, topic: str, msg: dict, now_s: float) -> None:
        self._print_on_change(INPUT, topic, msg["state"], f"mode {msg['mode']}", f"maze {msg['maze_id'] or NO_VALUE}")

    def _on_command(self, topic: str, msg: dict, now_s: float) -> None:
        sample = self._samples.get(msg["ball_seq"])
        if sample is None or sample.topic is not None:
            return
        sample.topic = topic
        sample.tilt_x_deg, sample.tilt_y_deg = msg["target_tilt_x_deg"], msg["target_tilt_y_deg"]

    def _on_platform_spec(self, topic: str, msg: dict, now_s: float) -> None:
        values = {variable["name"]: variable["value"] for variable in msg["variables"]}
        if MAX_TILT_NAME not in values:
            return
        self._limit_deg = float(values[MAX_TILT_NAME])
        self._print_on_change(INPUT, topic, f"{MAX_TILT_NAME} {self._limit_deg}")

    def _print_on_change(self, who: str, topic: str, value: str, *details: str) -> None:
        """Queues a line when the topic differs from what was printed last; a new value is shown as old -> new."""
        current, previous = (value, *details), self._last.get(topic)
        if current == previous:
            return
        self._last[topic] = current
        shown = value if previous is None or previous[0] == value else f"{previous[0]} -> {value}"
        self._waiting.append((who, topic, " | ".join([shown, *details])))

    def _ready_lines(self, now_s: float) -> list[Line]:
        lines: list[Line] = []
        while self._waiting:
            first = self._waiting[0]
            if not isinstance(first, _Sample):
                lines.append(self._waiting.popleft())
                continue
            if first.topic is None and now_s < first.not_answered_at_s():
                break  # its command can still come
            self._waiting.popleft()
            if self._samples.get(first.seq) is first:  # not when a later sample came with the same seq
                del self._samples[first.seq]
            lines += self._sample_lines(first)
        if self._sample_count and not self._samples and now_s - self._last_ball_at_s >= QUIET_S:
            lines += self._input_stopped_lines()
        return lines

    def _sample_lines(self, sample: _Sample) -> list[Line]:
        """Adds a decided sample to the open run; a sample with another outcome closes that run and opens one."""
        self._sample_count += 1
        self._answered_count += sample.topic is not None
        if self._each_sample:
            return [self._sample_line(sample)]
        lines: list[Line] = []
        if self._run and self._run[0].topic != sample.topic:
            lines.append(self._run_summary())
            self._run = []
        if not self._run:
            start = "answering each ball sample" if sample.topic else "ball samples not answered"
            lines.append((AUTO, sample.topic or NO_COMMAND, f"{start} (from seq {sample.seq})"))
        self._run.append(sample)
        return lines

    def _sample_line(self, sample: _Sample) -> Line:
        if sample.topic is None:
            return (AUTO, NO_COMMAND, f"seq {sample.seq} not answered | {sample.reason}")
        tilt = f"tilt x {sample.tilt_x_deg:.2f}, y {sample.tilt_y_deg:.2f} deg"
        return (AUTO, sample.topic, f"seq {sample.seq} answered | {tilt}" + self._limit_text(sample.largest_tilt_deg()))

    def _input_stopped_lines(self) -> list[Line]:
        lines = [self._run_summary()] if self._run else []
        lines.append((INPUT, T.VISION_BALL,
                      f"stopped after {_ball_samples(self._sample_count)} | {self._answered_count} answered"))
        self._run, self._sample_count, self._answered_count = [], 0, 0
        for topic in (T.GAME_STATE, PLATFORM_SPEC):  # the next sequence prints its own first lines again
            self._last.pop(topic, None)
        return lines

    def _run_summary(self) -> Line:
        run = self._run
        samples = f"{_ball_samples(len(run))} (seq {run[0].seq}..{run[-1].seq})"
        if run[0].topic is None:
            reason, _count = collections.Counter(sample.reason for sample in run).most_common(1)[0]
            return (AUTO, NO_COMMAND, f"{samples}, none answered | {reason}")
        largest_deg = max(sample.largest_tilt_deg() for sample in run)
        return (AUTO, run[0].topic, f"{samples}, all answered | largest tilt {largest_deg:.2f} deg"
                + self._limit_text(largest_deg))

    def _limit_text(self, tilt_deg: float) -> str:
        if self._limit_deg is None:
            return ""
        is_over = tilt_deg > self._limit_deg + LIMIT_TOLERANCE_DEG
        return f", limit {self._limit_deg}" + (" | !! OVER THE LIMIT" if is_over else "")


def _ball_samples(count: int) -> str:
    return f"{count} ball sample{'' if count == 1 else 's'}"


def _first_line(error: Exception) -> str:
    return str(error).splitlines()[0]


def format_line(line: Line, clock: datetime | None = None) -> str:
    who, topic, text = line
    time_text = (clock or datetime.now()).strftime("%H:%M:%S.%f")[:-3]
    return f"{time_text}  {who:>5} -> {topic:<{TOPIC_WIDTH}}  {text}"


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Print what the Auto Controller answers, in readable lines.")
    parser.add_argument("--each", action="store_true", help="one line for every ball sample instead of one per run")
    parser.add_argument("--host", default=T.BROKER_HOST, help="MQTT broker host")
    parser.add_argument("--port", type=int, default=T.BROKER_TCP_PORT, help="MQTT broker port")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    narrator = CommandNarrator(each_sample=args.each)
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ondos-command-narrator-{id(narrator):x}")

    def show(lines: list[Line]) -> None:
        for line in lines:
            print(format_line(line), flush=True)

    def on_connect(client, userdata, flags, reason_code, properties) -> None:
        for topic in narrator.topics():
            client.subscribe(topic)
        print(f"-- listening on {args.host}:{args.port}; INPUT = the played sequence, AUTO = the Auto Controller; "
              "Ctrl+C to stop", flush=True)

    def on_message(client, userdata, message: mqtt.MQTTMessage) -> None:
        if not message.payload:  # a cleared retained topic
            return
        show(narrator.message(message.topic, message.payload, time.monotonic()))

    client.on_connect, client.on_message = on_connect, on_message
    try:
        client.connect(args.host, args.port)
    except OSError as error:
        print(f"no broker at {args.host}:{args.port} ({error}); start it with "
              "mosquitto -c shared/bus/mosquitto.conf", file=sys.stderr)
        return 1
    is_connected = True
    try:
        while True:  # one thread: the bus is read in steps of TICK_S, so time can make lines ready in between
            was_connected, is_connected = is_connected, client.loop(timeout=TICK_S) == mqtt.MQTT_ERR_SUCCESS
            if not is_connected:
                if was_connected:
                    print("-- broker connection lost, trying again", flush=True)
                time.sleep(RECONNECT_WAIT_S)
                try:
                    client.reconnect()
                except OSError:
                    pass  # the broker is still away: the next round tries again
            show(narrator.tick(time.monotonic()))
    except KeyboardInterrupt:
        client.disconnect()
    return 0


if __name__ == "__main__":
    sys.exit(main())
