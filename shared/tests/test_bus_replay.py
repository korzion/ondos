"""Bus helper and playback tool against a real Mosquitto (skipped when mosquitto is not installed)."""
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

from shared import topics as T
from shared.bus import Bus
from shared.tests.mosquitto_process import free_port, start_mosquitto, stop_mosquitto, wait_until
from shared.tools.replay import Replayer, play_fixture

pytestmark = pytest.mark.skipif(shutil.which("mosquitto") is None, reason="needs mosquitto")
REPO_ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture()
def broker():
    # No config file: Ubuntu's AppArmor profile lets mosquitto read configs only from /etc/mosquitto.
    # Without one, mosquitto 2 runs in local-only mode (127.0.0.1, anonymous), which is what the tests need.
    port = free_port()
    p = start_mosquitto(["-p", str(port)], port)
    yield port
    stop_mosquitto(p)


def collect(port, patterns):
    got = []
    b = Bus("cs_app", port=port)
    for p in patterns:
        b.subscribe(p, lambda t, m, r: got.append((t, m)), accept_replay=True)
    b.connect()
    return b, got


BALL = {"x_mm": 1.0, "y_mm": 2.0, "vx_mm_s": 0.0, "vy_mm_s": 0.0, "is_visible": True, "is_predicted": False,
        "is_on_exit": False, "frame_age_ms": 20.0, "meas_x_mm": 1.0, "meas_y_mm": 2.0}


def test_publish_adds_envelope_and_online(broker):
    obs, got = collect(broker, ["vision/ball", "sys/online/+"])
    with Bus("vision", port=broker) as vision:
        vision.publish(T.VISION_BALL, BALL)
        vision.publish(T.VISION_BALL, BALL)
        time.sleep(0.3)
    time.sleep(0.3)
    obs.close()
    balls = [m for t, m in got if t == "vision/ball"]
    assert [m["seq"] for m in balls] == [0, 1]
    assert balls[0]["writer"] == "vision" and balls[0]["version"] == 1
    online = [m for t, m in got if t == "sys/online/vision"]
    assert online[0] is True and online[-1] is False


def test_bad_messages_and_replay_are_dropped(broker):
    obs, got = collect(broker, ["vision/ball"])
    plain = []
    obs.subscribe("vision/ball", lambda t, m, r: plain.append(m))  # does not accept replay
    with Bus("vision", port=broker, validate_messages=False) as raw:
        raw.publish(T.VISION_BALL, {**BALL, "x_mm": "oops"})           # bad type: dropped by receiver
        raw.publish_raw(T.VISION_BALL, {**raw.envelope(T.VISION_BALL), **BALL, "writer": "replay"})
        time.sleep(0.3)
    obs.close()
    assert obs.rejected == 1
    assert len(got) == 1 and got[0][1]["writer"] == "replay"
    assert plain == []


def test_publish_rejects_invalid_payload(broker):
    with Bus("vision", port=broker) as vision:
        with pytest.raises(Exception):
            vision.publish(T.VISION_BALL, {"x_mm": 1.0})


def test_fixture_mode_fills_envelope(broker, tmp_path):
    f = tmp_path / "in.jsonl"
    lines = [{"t_s": 0.0, "topic": "vision/ball", "msg": BALL},
             {"t_s": 0.05, "topic": "game/state", "msg": {"state": "playing", "mode": "ai", "game_id": "20261204-140500",
              "maze_id": "demo", "elapsed_s": 1.0, "cell": None, "distance_to_exit_cells": None,
              "progress_pct": 0.0, "result": "none"}},
             {"t_s": 0.1, "topic": "vision/ball", "msg": {**BALL, "writer": "replay"}}]
    f.write_text("\n".join(json.dumps(l) for l in lines))
    obs, got = collect(broker, ["vision/ball", "game/state", "sys/online/+"])
    assert play_fixture(f, port=broker) == 3
    time.sleep(0.3)
    obs.close()
    ball = [m for t, m in got if t == "vision/ball"]
    assert [m["writer"] for m in ball] == ["vision", "replay"]
    assert [m for t, m in got if t == "game/state"][0]["writer"] == "game_manager"
    assert {t for t, m in got if t.startswith("sys/online/") and m is True} >= {"sys/online/vision", "sys/online/game_manager"}


def test_replay_mode(broker, tmp_path):
    rec = tmp_path / "20261204-140500.jsonl"
    t0 = 1764849600.0
    env = lambda w, s, ts: {"timestamp_s": ts, "seq": s, "version": 1, "writer": w}
    rows = [{"type": "header", "format_version": 1, "game_id": "20261204-140500", "maze_id": "demo", "mode": "ai",
             "start_time_s": t0, "git_commit": None}]
    rows += [{"t_recv_s": t0 + i * 0.05, "topic": "vision/ball", "msg": {**env("vision", i, t0 + i * 0.05), **BALL}} for i in range(4)]
    rows += [{"t_recv_s": t0 + 0.06, "topic": "game/state", "msg": {"state": "playing"}},       # never replayed
             {"t_recv_s": t0 + 0.07, "topic": "cs/command", "msg": {"cmd": "pause"}},          # never replayed
             {"t_recv_s": t0 + 0.08, "topic": "sys/online/vision", "msg": True},               # never replayed
             {"t_recv_s": t0 + 0.09, "topic": "sys/reply/vision",                               # never replayed
              "msg": {**env("vision", 9, t0 + 0.09), "request_id": "cs_app-7", "cmd": "read_maze",
                      "result": "accepted", "reason": None}}]
    rec.write_text("\n".join(json.dumps(r) for r in rows))
    obs, got = collect(broker, ["#"])
    r = Replayer(rec, speed=2, port=broker)
    r.run()
    time.sleep(0.3)
    obs.close()
    balls = [m for t, m in got if t == "vision/ball"]
    assert r.sent == 4 and len(balls) == 4
    assert all(m["writer"] == "replay" for m in balls)
    assert [m["seq"] for m in balls] == [0, 1, 2, 3]
    gaps = [b["timestamp_s"] - a["timestamp_s"] for a, b in zip(balls, balls[1:])]
    assert all(abs(g - 0.025) < 1e-6 for g in gaps)   # speed 2 halves the gaps
    assert not any(t in ("game/state", "cs/command") or t.startswith("sys/reply/") for t, m in got)
    assert ("sys/online/replay", True) in got


def test_replay_skips_topic_whose_writer_is_online(broker, tmp_path):
    rec = tmp_path / "g.jsonl"
    t0 = 1764849600.0
    rows = [{"type": "header", "format_version": 1, "game_id": "20261204-140500", "maze_id": "demo", "mode": "ai",
             "start_time_s": t0, "git_commit": None},
            {"t_recv_s": t0, "topic": "vision/ball",
             "msg": {"timestamp_s": t0, "seq": 0, "version": 1, "writer": "vision", **BALL}}]
    rec.write_text("\n".join(json.dumps(r) for r in rows))
    with Bus("vision", port=broker):
        r = Replayer(rec, port=broker)
        r.run()
    assert r.sent == 0 and r.skipped == 1


def recorded(topic, writer, t_recv_s, fields):
    envelope = {"timestamp_s": t_recv_s, "seq": 0, "version": 1, "writer": writer}
    return {"t_recv_s": t_recv_s, "topic": topic, "msg": {**envelope, **fields}}


def write_recording(path, lines):
    header = {"type": "header", "format_version": 1, "game_id": "20261204-140500", "maze_id": "demo", "mode": "ai",
              "start_time_s": 1764849600.0, "git_commit": None}
    path.write_text("\n".join(json.dumps(line) for line in [header, *lines]))


def platform_spec(t_recv_s, names):
    variables = [{"name": name, "value": 5, "default": 5, "min": 0, "max": 10, "step": 1, "choices": None,
                  "is_live": True, "description": "test"}
                 for name in names]
    return recorded("platform/variables_spec", "bridge", t_recv_s, {"variables": variables})


def test_replay_skips_and_counts_invalid_lines(broker, tmp_path, capsys):
    rec = tmp_path / "g.jsonl"
    t0 = 1764849600.0
    write_recording(rec, [platform_spec(t0, ["max_tilt_deg", "serial_port"]),  # serial_port left the interface (#361)
                          recorded("vision/ball", "vision", t0 + 0.05, BALL),
                          platform_spec(t0 + 0.1, ["serial_port"]),
                          platform_spec(t0 + 0.15, ["max_tilt_deg"]),
                          recorded("vision/ball", "vision", t0 + 0.2, BALL)])
    obs, got = collect(broker, ["vision/ball", "platform/variables_spec"])
    r = Replayer(rec, port=broker)
    r.run()
    time.sleep(0.3)
    obs.close()
    assert [t for t, m in got] == ["vision/ball", "platform/variables_spec", "vision/ball"]
    assert (r.sent, r.skipped, r.invalid) == (3, 0, 2)
    reason = "line 2: platform/variables_spec: unknown variable(s) ['serial_port'] for key 'platform'"
    assert r.summary() == f"replayed 3 messages, skipped 0 (real writer online), 2 invalid ({reason})"
    assert capsys.readouterr().out.count("serial_port") == 1   # logged once per topic


def test_invalid_line_number_counts_blank_lines(broker, tmp_path):
    rec = tmp_path / "g.jsonl"
    write_recording(rec, [platform_spec(1764849600.0, ["serial_port"])])
    rec.write_text(rec.read_text().replace("\n", "\n\n"))   # header, blank line, spec
    r = Replayer(rec, port=broker)
    r.run()
    assert r.invalid_reasons[T.variables_spec("platform")].startswith("line 3: ")


def test_replay_goes_on_after_an_unknown_topic_and_a_first_line_without_timestamp(broker, tmp_path):
    rec = tmp_path / "g.jsonl"
    t0 = 1764849600.0
    write_recording(rec, [{"t_recv_s": t0, "topic": "vision/ball", "msg": {"x_mm": 1.0}},
                          recorded("vision/retired_topic", "vision", t0 + 0.05, {}),
                          recorded("vision/ball", "vision", t0 + 0.4, BALL)])
    obs = Bus("cs_app", port=broker)
    ages_s = []
    obs.subscribe("vision/ball", lambda t, m, t_recv_s: ages_s.append(t_recv_s - m["timestamp_s"]), accept_replay=True)
    obs.connect()
    r = Replayer(rec, port=broker)
    r.run()
    time.sleep(0.3)
    obs.close()
    assert (r.sent, r.invalid) == (1, 2)
    assert len(ages_s) == 1 and abs(ages_s[0]) < 0.2   # on the replay clock, not 0.4 s old


def test_summary_without_invalid_lines_does_not_mention_them(tmp_path):
    assert Replayer(tmp_path / "g.jsonl").summary() == "replayed 0 messages, skipped 0 (real writer online)"


def test_replayer_is_finished_when_the_file_ends(broker, tmp_path):
    # listen starts a new replay only after the last one is finished; a file that ended on its own
    # (no replay_stop) must count as finished too.
    rec = tmp_path / "g.jsonl"
    t0 = 1764849600.0
    rows = [{"type": "header", "format_version": 1, "game_id": "20261204-140500", "maze_id": "demo", "mode": "ai",
             "start_time_s": t0, "git_commit": None},
            {"t_recv_s": t0, "topic": "vision/ball",
             "msg": {"timestamp_s": t0, "seq": 0, "version": 1, "writer": "vision", **BALL}}]
    rec.write_text("\n".join(json.dumps(r) for r in rows))
    r = Replayer(rec, port=broker)
    assert not r.is_finished()
    r.run()
    assert r.is_finished()


def test_replayer_is_finished_when_the_file_is_not_a_recording(tmp_path):
    rec = tmp_path / "g.jsonl"
    rec.write_text(json.dumps({"t_recv_s": 0.0, "topic": "vision/ball", "msg": {}}))
    r = Replayer(rec)
    with pytest.raises(ValueError):
        r.run()
    assert r.is_finished()


def _start_listen(port: int, recordings: Path) -> tuple[subprocess.Popen, list[str]]:
    # Piped output in cp1254 (a Turkish Windows locale), like npm run station: a refusal line with a
    # character this encoding does not have must not end the tool.
    env = {**os.environ, "PYTHONIOENCODING": "cp1254"}
    p = subprocess.Popen([sys.executable, "-m", "shared.tools.replay", "--port", str(port), "listen",
                          "--recordings", str(recordings)], cwd=REPO_ROOT, env=env,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out: list[str] = []

    def read_lines():
        for line in p.stdout:
            out.append(line.decode("cp1254").rstrip())

    threading.Thread(target=read_lines, daemon=True).start()
    return p, out


def test_listen_refuses_bad_commands_and_plays_a_good_one(broker, tmp_path):
    t0 = 1764849600.0
    rows = [{"type": "header", "format_version": 1, "game_id": "20261204-140500", "maze_id": "demo", "mode": "ai",
             "start_time_s": t0, "git_commit": None},
            {"t_recv_s": t0, "topic": "vision/ball",
             "msg": {"timestamp_s": t0, "seq": 0, "version": 1, "writer": "vision", **BALL}}]
    (tmp_path / "20261204-140500.jsonl").write_text("\n".join(json.dumps(r) for r in rows))
    obs, got = collect(broker, ["vision/ball"])
    p, out = _start_listen(broker, tmp_path)
    cs = Bus("cs_app", port=broker, validate_messages=False)
    cs.connect()
    replay = lambda **fields: {**cs.envelope(T.CS_COMMAND), "cmd": "replay", "mode": None,
                               "file": "20261204-140500.jsonl", "speed": 1, **fields}
    def refuses_bad_name() -> bool:
        # Sent until the refusal line shows that listen has subscribed.
        cs.publish_raw(T.CS_COMMAND, replay(file="../日本.jsonl"))
        return any("not a recording file name" in l for l in out)

    try:
        assert wait_until(refuses_bad_name), out
        bad = [replay(file=None), replay(speed=3), replay(speed=None), [], None]
        missing_speed = replay()
        del missing_speed["speed"]
        for msg in [*bad, missing_speed]:
            cs.publish_raw(T.CS_COMMAND, msg)
        cs.publish_raw(T.CS_COMMAND, replay(speed=2))
        assert wait_until(lambda: any(m["writer"] == "replay" for t, m in got)), out
        assert wait_until(lambda: "replayed 1 messages, skipped 0 (real writer online)" in out), out
        assert p.poll() is None, out
        assert sum(l.startswith("refused cs/command:") for l in out) == len(bad) + 1, out
    finally:
        cs.close()
        obs.close()
        p.terminate()
        p.wait()


def test_unsubscribe_counts_and_stops_delivery(broker):
    got_a, got_b = [], []
    on_a = lambda t, m, r: got_a.append(m)
    on_b = lambda t, m, r: got_b.append(m)
    obs = Bus("cs_app", port=broker)
    obs.subscribe("vision/ball", on_a)
    obs.subscribe("vision/ball", on_b)
    obs.connect()
    with Bus("vision", port=broker) as vision:
        vision.publish(T.VISION_BALL, BALL)
        time.sleep(0.3)
        assert obs.unsubscribe("vision/ball", on_a) == 1   # only this callback
        vision.publish(T.VISION_BALL, BALL)
        time.sleep(0.3)
        assert obs.unsubscribe("vision/ball") == 1         # the rest of the pattern
        assert obs.unsubscribe("vision/ball") == 0         # nothing left
        vision.publish(T.VISION_BALL, BALL)
        time.sleep(0.3)
    obs.close()
    assert len(got_a) == 1 and len(got_b) == 2


def test_is_connected_follows_the_broker():
    port = free_port()
    bus = Bus("cs_app", port=port)
    assert not bus.is_connected()                  # before connect()
    broker = start_mosquitto(["-p", str(port)], port)
    try:
        bus.connect()
        assert bus.is_connected()
        broker.terminate()
        broker.wait()
        assert wait_until(lambda: not bus.is_connected())   # connection dropped
        broker = start_mosquitto(["-p", str(port)], port)
        assert wait_until(bus.is_connected)                 # automatic reconnect
        bus.close()
        assert not bus.is_connected()
    finally:
        broker.terminate()
        broker.wait()
