"""Tests of the platform bridge with fake serial ports and a fake bus (no board, no broker).
Run from the repository root:  python -m unittest discover tilting-platform/tests -v
(python -m pytest tilting-platform/tests -q runs them too.)"""
import sys
import tempfile
import threading
import time
import unittest
from math import inf, nan
from pathlib import Path
from unittest import mock

import serial

MODULE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MODULE_DIR))

from bridge import platform_bridge as pb  # noqa: E402
from bridge.bridge_config import DEFAULT_CONFIG_PATH, ConfigError, choose_serial_port, read_serial_port  # noqa: E402
from bridge.platform_bridge import PlatformBridge, open_serial_port  # noqa: E402
from bridge.variables import VARIABLES_range, SERIAL_WRITE_TIMEOUT_S  # noqa: E402
from shared import topics  # noqa: E402
from shared.bus import now_s  # noqa: E402
from shared.protocol.framing import FrameReader  # noqa: E402
from shared.protocol.packets import unpack  # noqa: E402

FAST_RECONNECT_S = 0.02
WAIT_S = 2.0
MQTT_CALLBACK_MAX_S = 0.1  # a cs/variables message with a port switch must return about at once
SLIDER_INTERVAL_S = 0.005  # a slider being moved sends its values this often


class FakePort:
    """Records writes, opens and closes. Errors can be set for read, in_waiting and write."""

    def __init__(self, name, ports):
        self.port, self.ports = name, ports
        self.written = bytearray()
        self.is_open = True
        self.write_error = None
        self.in_waiting_error = None
        self.read_s = 0.005
        self.is_reading = False
        self.closed_during_read = False
        ports.events.append(("open", name))
        ports.open_names.add(name)

    def write(self, data):
        if not self.is_open:
            raise serial.PortNotOpenError()
        if self.write_error:
            raise self.write_error
        self.written += data

    @property
    def in_waiting(self):
        if not self.is_open:
            if self.ports.linux:  # pyserial on Linux calls ioctl(self.fd) with fd = None, no is_open check
                raise TypeError("argument must be an int, or have a fileno() method.")
            raise serial.PortNotOpenError()
        if self.in_waiting_error:
            raise self.in_waiting_error
        return 0

    def read(self, size):
        self.is_reading = True
        time.sleep(self.read_s)
        self.is_reading = False
        return b""

    def close(self):
        self.closed_during_read |= self.is_reading
        if self.is_open:
            self.is_open = False
            self.ports.events.append(("close", self.port))
            self.ports.open_names.discard(self.port)

    def packets(self):
        reader = FrameReader()
        return [unpack("serial", p) for p in reader.feed(bytes(self.written))]

    def names(self):
        return [name if name != "Command" else f"Command:{fields['cmd']}" for name, fields in self.packets()]


class FakePorts:
    """Stands in for serial.serial_for_url and list_ports. Like Windows, an open port can't be opened twice.
    linux = True: in_waiting on a closed port raises TypeError, like pyserial on Linux."""

    def __init__(self, available=("COM5", "COM7")):
        self.available = set(available)
        self.open_names = set()
        self.events = []
        self.opened = {}
        self.open_kwargs = []
        self.linux = False
        self.blocked = {}

    def block_open(self, url):
        """The next open of url sets started, then waits until release is set."""
        started, release = threading.Event(), threading.Event()
        self.blocked[url] = (started, release)
        return started, release

    def open(self, url, **kwargs):
        if url in self.blocked:
            started, release = self.blocked.pop(url)
            started.set()
            release.wait(WAIT_S)
        if url not in self.available:
            raise serial.SerialException(f"could not open port {url}")
        if url in self.open_names:
            raise serial.SerialException(f"could not open port {url}: PermissionError(13, 'Access is denied.')")
        self.open_kwargs.append(kwargs)
        self.opened[url] = FakePort(url, self)
        return self.opened[url]

    def comports(self):
        return [mock.Mock(device=d) for d in sorted(self.available)]


class FakeBus:
    def __init__(self):
        self.published = []

    def subscribe(self, topic, callback):
        pass

    def publish(self, topic, fields):
        self.published.append((topic, fields))

    def spec_value(self, key, name):
        spec = [m for t, m in self.published if t == topics.variables_spec(key)][-1]
        return next(v["value"] for v in spec["variables"] if v["name"] == name)


def wait_until(condition, timeout_s=WAIT_S):
    end = time.monotonic() + timeout_s
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.01)
    return False


class BridgeTestCase(unittest.TestCase):
    def setUp(self):
        self.ports = FakePorts()
        patches = [mock.patch.object(pb.serial, "serial_for_url", self.ports.open),
                   mock.patch.object(pb.list_ports, "comports", self.ports.comports),
                   mock.patch("bridge.mqtt_handler.list_ports.comports", self.ports.comports),
                   mock.patch.object(pb, "RECONNECT_INTERVAL_S", FAST_RECONNECT_S)]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        self.port = open_serial_port("COM5")
        self.bus = FakeBus()
        self.bridge = PlatformBridge(self.port, self.bus)

    def start_reader(self):
        self.bridge.running = True
        self.bridge.serial_thread = threading.Thread(target=self.bridge._read_loop, daemon=True)
        self.bridge.serial_thread.start()
        self.addCleanup(self.bridge.stop)

    def platform_vars(self, timestamp_s=None, **values):
        msg = {"timestamp_s": now_s() if timestamp_s is None else timestamp_s, **values}
        self.bridge.handle_mqtt_message(topics.cs_variables("platform"), msg)

    def glove_vars(self, **values):
        self.bridge.handle_mqtt_message(topics.cs_variables("glove"), {"timestamp_s": now_s(), **values})


class TestSerialConnection(BridgeTestCase):
    """Review items 1-3 and 6."""

    def test_each_open_uses_the_write_timeout_and_starts_with_0x00(self):
        self.assertEqual(self.ports.open_kwargs[-1]["write_timeout"], SERIAL_WRITE_TIMEOUT_S)
        self.assertEqual(bytes(self.port.written[:1]), b"\x00")
        self.assertTrue(self.bridge.reopen_serial_port("COM7"))
        self.assertEqual(self.ports.open_kwargs[-1]["write_timeout"], SERIAL_WRITE_TIMEOUT_S)
        self.assertEqual(bytes(self.ports.opened["COM7"].written[:1]), b"\x00")

    def test_reconnect_closes_the_old_handle_before_reopening_the_same_port(self):
        self.assertTrue(self.bridge.reopen_serial_port("COM5"))  # FakePorts refuses a second open, like Windows
        self.assertEqual(self.ports.events[-2:], [("close", "COM5"), ("open", "COM5")])

    def test_switch_opens_the_new_port_first_and_keeps_the_old_one_on_failure(self):
        self.assertTrue(self.bridge.reopen_serial_port("COM7"))
        self.assertEqual(self.ports.events[-2:], [("open", "COM7"), ("close", "COM5")])

        com7 = self.bridge.serial_port
        self.assertFalse(self.bridge.reopen_serial_port("COM9"))  # not available
        self.assertIs(self.bridge.serial_port, com7)
        self.assertTrue(com7.is_open)

    def test_linux_unplug_oserror_from_in_waiting_does_not_stop_the_reader(self):
        self.start_reader()
        self.port.in_waiting_error = OSError(5, "Input/output error")
        self.assertTrue(wait_until(lambda: self.bridge.serial_port is not self.port), "reader did not reconnect")
        self.assertTrue(self.bridge.serial_thread.is_alive())
        self.assertFalse(self.bridge.port_lost)

    def test_linux_unplug_with_a_failed_first_retry_keeps_the_reader_running(self):
        self.ports.linux = True
        self.start_reader()
        self.ports.available.discard("COM5")  # unplugged: the first retry fails and leaves a closed handle
        self.port.in_waiting_error = OSError(5, "Input/output error")
        self.assertTrue(wait_until(lambda: self.bridge.port_lost))
        time.sleep(5 * FAST_RECONNECT_S)  # several failed retries
        self.assertTrue(self.bridge.serial_thread.is_alive(), "the reader read the closed port")

        self.ports.available.add("COM5")  # plugged back in
        self.assertTrue(wait_until(lambda: not self.bridge.port_lost), "no reconnect when the board came back")
        self.assertTrue(self.bridge.serial_port.is_open)
        self.assertTrue(self.bridge.serial_thread.is_alive())

    def test_a_port_is_never_closed_during_a_read(self):
        # Only the reader thread reopens ports, as in the bridge; a reconnect closes the port after a failed read.
        self.port.read_s = 0.2
        self.start_reader()
        self.assertTrue(wait_until(lambda: self.port.is_reading))
        self.platform_vars(serial_port="COM7")  # switch: the reader closes COM5 after its read
        self.assertTrue(wait_until(lambda: self.bridge.serial_port.port == "COM7"))
        self.assertFalse(self.port.closed_during_read)

        com7 = self.bridge.serial_port
        com7.read_s = 0.2
        self.assertTrue(wait_until(lambda: com7.is_reading))
        self.bridge.stop()  # stop: closes COM7 after the reader's last read
        self.assertFalse(com7.closed_during_read)

    def test_an_error_from_the_old_port_after_a_switch_is_ignored(self):
        old_port = self.port
        self.assertTrue(self.bridge.reopen_serial_port("COM7"))
        with mock.patch.object(pb, "RECONNECT_INTERVAL_S", 1.0):
            start = time.monotonic()
            self.bridge._reconnect(old_port)
            self.assertLess(time.monotonic() - start, 0.5, "the new port stopped reading for the reconnect wait")
        self.assertFalse(self.bridge.port_lost)
        self.assertIs(self.bridge.serial_port, self.ports.opened["COM7"])

    def test_a_stuck_write_reconnects_and_keeps_the_e_stop(self):
        self.start_reader()
        self.port.write_error = serial.SerialTimeoutException("Write timeout")
        self.bridge.send_command("e_stop")
        self.assertTrue(wait_until(lambda: self.bridge.serial_port is not self.port), "no reconnect after the timeout")
        new_port = self.bridge.serial_port
        self.assertTrue(wait_until(lambda: "Command:e_stop" in new_port.names()))
        self.assertEqual(new_port.names()[0], "Command:e_stop")
        self.assertFalse(self.bridge.is_e_stop_pending)


class TestPortSwitch(BridgeTestCase):
    """A port switch runs on the reader thread, like every reconnect: the two never overlap,
    and the MQTT thread (with an e_stop behind it) never waits for a port to open."""

    def wait_until_uses_only(self, name):
        self.assertTrue(wait_until(lambda: self.bus.spec_value("platform", "serial_port") == name),
                        f"the spec does not show {name}")
        self.assertEqual(self.bridge.serial_port.port, name)
        self.assertEqual(self.bridge.platform_variables["serial_port"], name)
        self.assertEqual(self.ports.open_names, {name})

    def test_a_switch_does_not_hold_up_the_mqtt_thread_or_an_e_stop(self):
        self.start_reader()
        started, release = self.ports.block_open("COM7")
        start = time.monotonic()
        self.platform_vars(serial_port="COM7")
        self.bridge.send_command("e_stop")
        self.assertLess(time.monotonic() - start, MQTT_CALLBACK_MAX_S, "the MQTT thread waited for the switch")
        self.assertIn("Command:e_stop", self.port.names())

        self.assertTrue(started.wait(WAIT_S), "the reader did not start the switch")
        release.set()
        self.wait_until_uses_only("COM7")

    def test_a_switch_while_the_port_is_lost_does_not_reopen_the_old_port(self):
        self.start_reader()
        self.ports.available.discard("COM5")  # unplugged
        self.port.in_waiting_error = OSError(5, "Input/output error")
        self.assertTrue(wait_until(lambda: self.bridge.port_lost))

        self.platform_vars(serial_port="COM7")
        self.wait_until_uses_only("COM7")
        self.ports.available.add("COM5")  # the old board comes back: the bridge stays on COM7
        time.sleep(5 * FAST_RECONNECT_S)
        self.assertFalse(self.bridge.port_lost)
        self.assertEqual(self.ports.events.count(("open", "COM5")), 1)  # only the open in setUp
        self.wait_until_uses_only("COM7")

    def test_a_saved_port_sent_again_is_not_a_choice(self):
        before_start_s = self.bridge.started_s - 60
        self.platform_vars(timestamp_s=before_start_s, serial_port="COM7", max_tilt_deg=10.0)  # retained, earlier run
        self.assertIsNone(self.bridge.requested_port)  # the port stays the one from --port or the config file
        self.assertEqual(self.bridge.platform_variables["max_tilt_deg"], 10.0)  # other saved values still apply

        self.platform_vars(serial_port="COM7", max_tilt_deg=11.0)  # a slider move sends the saved port again
        self.assertIsNone(self.bridge.requested_port)

        self.platform_vars(serial_port="COM7", max_tilt_deg=11.0)  # the same message again: a released slider
        self.platform_vars(serial_port="COM7", max_tilt_deg=11.0)  # or an MQTT reconnect
        self.assertIsNone(self.bridge.requested_port)

    def test_another_port_is_a_choice(self):
        self.platform_vars(serial_port="COM5", max_tilt_deg=10.0)  # the current port: nothing to do
        self.assertIsNone(self.bridge.requested_port)
        self.platform_vars(serial_port="COM7", max_tilt_deg=10.0)
        self.assertEqual(self.bridge.requested_port, "COM7")

    def test_an_e_stop_during_a_switch_goes_to_the_old_port_and_first_to_the_new_one(self):
        self.start_reader()
        started, release = self.ports.block_open("COM7")
        self.platform_vars(serial_port="COM7")
        self.assertTrue(started.wait(WAIT_S), "the reader did not start the switch")
        self.bridge.send_command("e_stop")
        self.assertIn("Command:e_stop", self.port.names())

        release.set()
        self.wait_until_uses_only("COM7")
        self.assertEqual(self.ports.opened["COM7"].names()[:1], ["Command:e_stop"])
        self.assertFalse(self.bridge.is_e_stop_for_new_port)

    def test_an_e_stop_the_new_port_fails_to_take_goes_first_after_reconnecting(self):
        is_first_com7 = [True]

        def open_with_a_failing_first_com7(url):
            port = open_serial_port(url)  # writes 0x00 first, as in the bridge
            if url == "COM7" and is_first_com7[0]:
                is_first_com7[0] = False
                port.write_error = serial.SerialException("device disconnected")  # lost right after the open
            return port

        p = mock.patch.object(pb, "open_serial_port", open_with_a_failing_first_com7)
        p.start()
        self.addCleanup(p.stop)
        self.start_reader()
        started, release = self.ports.block_open("COM7")
        self.platform_vars(serial_port="COM7")
        self.assertTrue(started.wait(WAIT_S), "the reader did not start the switch")
        self.bridge.send_command("e_stop")  # reaches COM5; COM7 must get it too
        release.set()

        # the reconnect opens COM7 again; FakePorts keeps the newest handle
        self.assertTrue(wait_until(lambda: self.ports.events.count(("open", "COM7")) == 2), "no reconnect")
        second_com7 = self.ports.opened["COM7"]
        self.assertTrue(wait_until(lambda: len(second_com7.names()) > 0))
        self.assertEqual(second_com7.names()[0], "Command:e_stop")
        self.assertFalse(self.bridge.is_e_stop_pending)

    def test_an_e_stop_during_a_failed_switch_is_not_sent_again_later(self):
        self.start_reader()
        started, release = self.ports.block_open("COM7")
        self.platform_vars(serial_port="COM7")
        self.assertTrue(started.wait(WAIT_S), "the reader did not start the switch")
        self.bridge.send_command("e_stop")
        self.ports.available.discard("COM7")  # the open fails: the bridge stays on COM5, which has the e_stop
        release.set()

        self.assertTrue(wait_until(lambda: not self.bridge.is_switching))
        self.assertFalse(self.bridge.is_e_stop_for_new_port)
        self.assertFalse(self.bridge.is_e_stop_pending)
        self.assertIs(self.bridge.serial_port, self.port)

    def test_an_error_while_listing_ports_does_not_stop_the_reader(self):
        self.start_reader()
        with mock.patch.object(pb.list_ports, "comports", side_effect=OSError("cannot list the ports")):
            with self.bridge.request_lock:
                self.bridge.requested_port = "COM7"
            self.assertTrue(wait_until(lambda: self.bridge.requested_port is None and not self.bridge.is_switching))
        self.assertTrue(self.bridge.serial_thread.is_alive())
        self.assertIs(self.bridge.serial_port, self.port)


class TestReconnectWhileValuesArrive(BridgeTestCase):
    """The Control Station sends every value with each slider move. A serial_port in those messages that is
    the current port or can't be used must not hold up a reconnect or the saved e_stop."""

    def setUp(self):
        super().setUp()
        self.start_reader()
        self.port.write_error = serial.SerialException("device disconnected")
        self.bridge.send_command("e_stop")  # saved: the port is lost
        self.assertTrue(self.bridge.is_e_stop_pending)

    def keep_moving_a_slider(self, *serial_ports):
        """A cs/variables/platform message every SLIDER_INTERVAL_S, with these serial_port values in turn."""
        stop = threading.Event()

        def send():
            count = 0
            while not stop.is_set():
                self.platform_vars(serial_port=serial_ports[count % len(serial_ports)], max_tilt_deg=float(count % 15))
                count += 1
                time.sleep(SLIDER_INTERVAL_S)

        sender = threading.Thread(target=send, daemon=True)
        sender.start()
        self.addCleanup(sender.join, WAIT_S)
        self.addCleanup(stop.set)

    def assert_reconnects_and_sends_the_e_stop_first(self):
        self.assertTrue(wait_until(lambda: self.bridge.serial_port is not self.port), "the reconnect was held up")
        new_port = self.bridge.serial_port
        self.assertEqual(new_port.port, "COM5")
        self.assertTrue(wait_until(lambda: len(new_port.names()) > 0))
        self.assertEqual(new_port.names()[0], "Command:e_stop")

    def test_the_current_port_sent_again(self):
        self.keep_moving_a_slider("COM5")
        self.assert_reconnects_and_sends_the_e_stop_first()

    def test_ports_that_are_not_found(self):
        self.keep_moving_a_slider("COM8", "COM9")  # each one differs from the last, so each is a choice
        self.assert_reconnects_and_sends_the_e_stop_first()


class TestSettingsResend(BridgeTestCase):
    """An ESP32 that restarted gets its settings back without a change in the Control Station."""

    def test_settings_are_sent_again_with_the_current_values(self):
        p = mock.patch.object(pb, "SETTINGS_RESEND_INTERVAL_S", FAST_RECONNECT_S)
        p.start()
        self.addCleanup(p.stop)
        self.bridge.start()
        self.addCleanup(self.bridge.stop)

        self.platform_vars(max_tilt_deg=5.0)
        sent_after_change = len(self.port.packets())
        self.assertTrue(wait_until(lambda: len(self.port.packets()) >= sent_after_change + 2), "Settings not resent")
        name, fields = self.port.packets()[-1]
        self.assertEqual(name, "Settings")
        self.assertEqual(fields["max_tilt_deg"], 5.0)

    def test_stop_ends_the_resend(self):
        self.bridge.start()
        self.bridge.stop()
        self.assertFalse(self.bridge.settings_thread.is_alive())


class TestSafety(BridgeTestCase):
    """Review items 4 and 5."""

    def game_state(self, age_s, state="playing", mode="glove"):
        return {"timestamp_s": now_s() - age_s, "state": state, "mode": mode, "maze_id": "m1"}

    def test_old_game_state_sends_no_host_state(self):
        self.bridge.handle_mqtt_message(topics.GAME_STATE, self.game_state(age_s=5.0))
        self.assertEqual(self.port.names(), [])

    def test_fresh_game_state_sends_host_state(self):
        self.bridge.handle_mqtt_message(topics.GAME_STATE, self.game_state(age_s=0.0))
        self.assertEqual(self.port.names(), ["HostState"])

    def test_a_target_that_is_not_finite_never_passes_the_gate(self):
        """A-R3: reject NaN. JSON cannot carry NaN over the bus, so A-T3 cannot send one: it is tested here."""
        self.bridge.handle_mqtt_message(topics.GAME_STATE, self.game_state(age_s=0.0, mode="ai"))
        good = {"target_tilt_x_deg": 1.0, "target_tilt_y_deg": -1.0, "maze_id": "m1"}
        self.assertTrue(self.bridge.passes_gate(topics.AI_TARGET_TILT, good, now_s()))

        for bad in (nan, inf, -inf):
            for axis in ("target_tilt_x_deg", "target_tilt_y_deg"):
                with self.subTest(value=bad, axis=axis):
                    self.assertFalse(self.bridge.passes_gate(topics.AI_TARGET_TILT, {**good, axis: bad}, now_s()))
                    self.bridge.handle_mqtt_message(topics.AI_TARGET_TILT, {**good, axis: bad})
        self.assertEqual(self.port.names(), ["HostState"])  # no TargetTilt reached the port

    def test_warning_needs_a_fresh_game_state(self):
        warning = {"kind": "not_moving", "intensity_pct": 50}
        self.bridge.handle_mqtt_message(topics.GAME_STATE, self.game_state(age_s=5.0))
        self.bridge.handle_mqtt_message(topics.GAME_WARNING, warning)
        self.assertEqual(self.port.names(), [])

        self.bridge.handle_mqtt_message(topics.GAME_STATE, self.game_state(age_s=0.0))
        self.bridge.handle_mqtt_message(topics.GAME_WARNING, warning)
        self.assertEqual(self.port.names(), ["HostState", "Warning"])

        # the same game/state ages while no new one comes
        self.bridge.game_state["timestamp_s"] -= topics.GAME_STATE_MAX_AGE_MS / 1000
        self.bridge.handle_mqtt_message(topics.GAME_WARNING, warning)
        self.assertEqual(self.port.names(), ["HostState", "Warning"])

    def test_lost_e_stop_goes_first_after_reconnecting(self):
        self.port.write_error = serial.SerialException("device disconnected")
        self.bridge.send_command("e_stop")
        self.assertTrue(self.bridge.is_e_stop_pending)

        self.assertTrue(self.bridge.reopen_serial_port("COM5"))
        new_port = self.bridge.serial_port
        self.assertEqual(bytes(new_port.written[:1]), b"\x00")
        self.assertEqual(new_port.names(), ["Command:e_stop", "Settings"])

    def test_a_saved_e_stop_is_the_first_packet_even_when_another_one_is_sent_meanwhile(self):
        self.port.write_error = serial.SerialException("device disconnected")
        self.bridge.send_command("e_stop")
        host_state = {"state": "playing", "mode": "glove"}
        close_port = self.bridge._close_port

        def close_after_another_packet(port):
            # the switch closes the old port after the swap: another thread sends a HostState right then
            sender = threading.Thread(target=self.bridge.send_packet, args=("HostState", host_state))
            sender.start()
            sender.join(WAIT_S)
            close_port(port)

        with mock.patch.object(self.bridge, "_close_port", close_after_another_packet):
            self.assertTrue(self.bridge.reopen_serial_port("COM7"))
        self.assertEqual(self.ports.opened["COM7"].names(), ["Command:e_stop", "HostState", "Settings"])
        self.assertFalse(self.bridge.is_e_stop_pending)

    def test_clear_e_stop_is_never_replayed_and_never_cancels_a_saved_e_stop(self):
        self.port.write_error = serial.SerialException("device disconnected")
        self.bridge.send_command("e_stop")
        self.bridge.send_command("clear_e_stop")
        self.assertTrue(self.bridge.is_e_stop_pending)

        self.assertTrue(self.bridge.reopen_serial_port("COM5"))
        self.assertEqual(self.bridge.serial_port.names(), ["Command:e_stop", "Settings"])

    def test_a_sent_e_stop_is_not_saved(self):
        self.bridge.send_command("e_stop")
        self.assertFalse(self.bridge.is_e_stop_pending)
        self.assertEqual(self.port.names(), ["Command:e_stop"])


class TestVariables(BridgeTestCase):
    """Review items 7 and 8."""

    def test_out_of_range_numbers_are_clamped(self):
        self.platform_vars(max_tilt_speed_deg_s=5.0)
        self.assertEqual(self.bridge.platform_variables["max_tilt_speed_deg_s"], 20.0)
        self.assertEqual(self.bus.spec_value("platform", "max_tilt_speed_deg_s"), 20.0)
        self.platform_vars(max_tilt_speed_deg_s=500)
        self.assertEqual(self.bridge.platform_variables["max_tilt_speed_deg_s"], 120.0)
        self.glove_vars(vibration_intensity_pct=-3)
        self.assertEqual(self.bridge.glove_variables["vibration_intensity_pct"], 0)
        self.assertEqual(self.port.names(), ["Settings", "Settings", "Settings"])

    def test_very_large_integers_are_clamped_without_errors(self):
        self.platform_vars(max_tilt_deg=10 ** 400)
        self.glove_vars(vibration_intensity_pct=-(10 ** 400), filter_strength=10 ** 400)
        self.assertEqual(self.bridge.platform_variables["max_tilt_deg"], 15.0)
        self.assertEqual(self.bridge.glove_variables["vibration_intensity_pct"], 0)
        self.assertEqual(self.bridge.glove_variables["filter_strength"], 1.0)

    def test_wrong_types_nan_and_infinity_are_dropped(self):
        for bad in (nan, inf, -inf, "12", None, True, [3]):
            self.platform_vars(max_tilt_deg=bad)
        self.glove_vars(vibration_intensity_pct=40.5)  # not a whole number for an int
        self.assertEqual(self.bridge.platform_variables["max_tilt_deg"], VARIABLES_range["max_tilt_deg"]["default"])
        self.assertEqual(self.bridge.glove_variables["vibration_intensity_pct"], 100)
        self.assertEqual(self.port.names(), [])

    def test_filter_strength_has_a_range_so_1e39_is_clamped(self):
        self.glove_vars(filter_strength=1e39)
        self.assertEqual(self.bridge.glove_variables["filter_strength"], 1.0)
        self.glove_vars(filter_strength=0.4)
        self.assertAlmostEqual(self.bridge.glove_variables["filter_strength"], 0.4)
        self.assertEqual(self.port.names(), ["Settings"])  # 1.0 was already the value

    def test_a_value_that_cannot_be_packed_is_never_saved(self):
        with mock.patch.dict(VARIABLES_range["filter_strength"], {"min": None, "max": None}):
            self.glove_vars(filter_strength=1e39)
            self.assertEqual(self.bridge.glove_variables["filter_strength"], 1.0)
            self.glove_vars(vibration_intensity_pct=40)  # later Settings packets still work
        self.assertEqual(self.port.names(), ["Settings"])


class TestBridgeConfig(unittest.TestCase):
    """The port starts from the configuration file; --port overrides it for one run."""

    def write_config(self, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / "bridge_config.json"
        path.write_text(text, encoding="utf-8")
        return path

    def test_the_port_comes_from_the_config_file_without_port(self):
        path = self.write_config('{"$comment": "test", "serial_port": "/dev/ttyUSB0"}')
        self.assertEqual(choose_serial_port(None, path), "/dev/ttyUSB0")

    def test_port_wins_over_the_config_file(self):
        path = self.write_config('{"serial_port": "COM5"}')
        self.assertEqual(choose_serial_port("loop://", path), "loop://")
        self.assertEqual(choose_serial_port("loop://", Path("missing.json")), "loop://")  # the file isn't needed

    def test_a_missing_or_wrong_config_file_is_reported(self):
        for text in ("not json", "[]", "{}", '{"serial_port": ""}', '{"serial_port": 5}'):
            with self.subTest(text=text), self.assertRaises(ConfigError):
                choose_serial_port(None, self.write_config(text))
        with self.assertRaises(ConfigError):
            choose_serial_port(None, Path("missing.json"))
        not_utf8 = self.write_config("")
        not_utf8.write_bytes('{"serial_port": "COM5"}'.encode("utf-16"))
        with self.assertRaises(ConfigError):
            choose_serial_port(None, not_utf8)

    def test_the_repository_config_file_is_valid(self):
        self.assertTrue(read_serial_port(DEFAULT_CONFIG_PATH))



class TestGloveInjection(BridgeTestCase):
    """Test-only --inject option for A-T2."""

    def write_fixture(self, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / "glove_data.json"
        path.write_text(text, encoding="utf-8")
        return path

    def test_inject_waits_for_playing_glove_and_streams_frames(self):
        path = self.write_fixture(
            '{"sample_rate_hz": 50, "steps": [{"hand_tilt_x_deg": 10.0, "hand_tilt_y_deg": -5.0, "hold_s": 0.08}]}'
        )
        bridge = PlatformBridge(self.port, self.bus, inject_path=path)
        bridge.start()
        self.addCleanup(bridge.stop)

        # Must not inject before a fresh playing/glove game/state arrives
        bridge.handle_mqtt_message(
            topics.GAME_STATE,
            {"timestamp_s": now_s(), "state": "setup", "mode": "glove", "maze_id": "m1"},
        )
        time.sleep(0.05)
        self.assertNotIn("InjectGloveData", self.port.names())

        bridge.handle_mqtt_message(
            topics.GAME_STATE,
            {"timestamp_s": now_s(), "state": "playing", "mode": "glove", "maze_id": "m1"},
        )
        self.assertTrue(
            wait_until(lambda: any(name == "InjectGloveData" for name, _ in self.port.packets())),
            "no InjectGloveData packets sent",
        )
        injected = [fields for name, fields in self.port.packets() if name == "InjectGloveData"]
        self.assertAlmostEqual(injected[0]["hand_tilt_x_deg"], 10.0, places=3)
        self.assertAlmostEqual(injected[0]["hand_tilt_y_deg"], -5.0, places=3)
        self.assertAlmostEqual(injected[0]["az_m_s2"], 9.81, places=2)
        self.assertTrue(injected[0]["is_calibrated"])

    def test_invalid_inject_config_fails_fast(self):
        with self.assertRaises(OSError):
            PlatformBridge(self.port, self.bus, inject_path=Path("missing_glove_data.json"))
        for bad in (
            '{"sample_rate_hz": 0, "steps": [{"hand_tilt_x_deg": 0, "hand_tilt_y_deg": 0, "hold_s": 0.1}]}',
            '{"sample_rate_hz": 50, "steps": []}',
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                PlatformBridge(self.port, self.bus, inject_path=self.write_fixture(bad))


if __name__ == "__main__":
    unittest.main()
