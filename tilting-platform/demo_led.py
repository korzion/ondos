"""Five-LED front panel check, through the bridge. A demo, not one of the A-T tests.

    python -m platformio run -e esp32-s3-n16r8-led -t upload      (in firmware/; the LED build, it includes the test build)
    python demo_led.py --bridge-port COM4
    python demo_led.py --bridge-port COM4 --yes  # no questions (only the board's state is checked)

WIRING: each LED  GPIO --- 330 ohm --- LED long leg (anode) ... LED short leg (cathode) --- GND

    white   GPIO 38   simple mode          steady on
    red     GPIO 39   E-stop               steady on while the E-stop is active
    yellow  GPIO 40   glove mode           steady on
    blue    GPIO 41   AI mode              steady on
    green   GPIO 42   glove calibration    never on (there is no glove)

At power-on white, red, yellow and blue light for 1.5 s (lamp test). The old single mode LED on GPIO 7 is OFF in this build.
The pins are in firmware/src/LedPanel.h. The glove stage needs the fake glove of the test build (physical glove OFF).
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # repo root, for `import shared`

from shared import topics as T  # noqa: E402
from demo_all import Report, Rig, ask, is_ready, wait_enter  # noqa: E402
from demo_maze import DemoError, MODULE_DIR  # noqa: E402

MODE_WAIT_S = 5.0
E_STOP_WAIT_S = 1.0
GLOVE_HOLD_S = 120.0  # the fake hand stays level this long (one pose)
STAGES = (  # (name, game mode, what you should see)
    ("simple", "simple", "only the WHITE LED is on, steady"),
    ("ai", "ai", "only the BLUE LED is on, steady"),
    ("glove", "glove", "only the YELLOW LED is on, steady"),
)


def led_mode_stage(rig: Rig, report: Report, args, name: str, mode: str, see: str) -> None:
    rig.set_game("playing", mode)
    seen = rig.wait_for(lambda m: m["mode"] == mode and not m["is_e_stop"], MODE_WAIT_S)
    if not report.check(f"{name}: platform/state mode = {mode}", seen is not None,
                        "" if seen else f"mode is {(rig.latest() or {}).get('mode')}"):
        rig.set_game("setup", mode)
        return
    report.check(f"you saw: {name} mode: {see} (green is off)", ask(f"{name} mode: is it right? ({see}; green off)", args.yes))
    rig.set_game("setup", mode)
    time.sleep(0.3)


def led_e_stop_stage(rig: Rig, report: Report, args) -> None:
    rig.set_game("playing", "simple")
    rig.wait_for(lambda m: m["mode"] == "simple" and not m["is_e_stop"], MODE_WAIT_S)
    wait_enter("A software E-stop will be sent: watch the RED LED", args.yes)
    rig.command("e_stop")
    seen = rig.wait_for(lambda m: m["is_e_stop"], E_STOP_WAIT_S)
    report.check("E-stop: is_e_stop = 1", seen is not None, "" if seen else "not seen")
    report.check("you saw: the RED LED is on during the E-stop", ask("Is the RED LED on?", args.yes))
    rig.command("clear_e_stop")
    report.check("E-stop: clear_e_stop ends it", rig.wait_for(is_ready, 3.0) is not None)
    time.sleep(0.3)
    report.check("you saw: the RED LED is off after clear_e_stop", ask("Is the RED LED off now?", args.yes))
    rig.set_game("setup", "simple")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bridge-port", required=True, help="serial port of the board, e.g. COM4")
    parser.add_argument("--yes", action="store_true", help="no questions: answer yes to every 'did you see'")
    parser.add_argument("--skip-glove", action="store_true", help="skip the glove stage (firmware without the fake glove)")
    parser.add_argument("--broker-host", default=T.BROKER_HOST)
    parser.add_argument("--broker-port", type=int, default=T.BROKER_TCP_PORT)
    args = parser.parse_args()
    if not (MODULE_DIR / "bridge").is_dir():
        parser.error("there is no bridge/ folder here: update this branch from main first")

    report = Report("LED")
    print("\n=== LED panel (white 38, red 39, yellow 40, blue 41, green 42) ===")
    inject = None if args.skip_glove else [{"hand_tilt_x_deg": 0.0, "hand_tilt_y_deg": 0.0, "hold_s": GLOVE_HOLD_S}]
    try:
        with Rig(args.bridge_port, args.broker_host, args.broker_port, inject) as rig:
            rig.wait_ready()
            print("  Watch the LEDs. (white, red, yellow and blue all light for 1.5 s when the board powers on.)")
            for name, mode, see in STAGES:
                if mode == "glove" and args.skip_glove:
                    report.skip("glove mode LED", "--skip-glove")
                    continue
                print(f"  {name} mode")
                led_mode_stage(rig, report, args, name, mode, see)
            print("  E-stop")
            led_e_stop_stage(rig, report, args)
    except DemoError as error:
        report.check("the test could run", False, str(error))
    except KeyboardInterrupt:
        report.check("the test was not interrupted", False, "Ctrl+C")
    report.finish()
    return 0 if report.outcome == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
