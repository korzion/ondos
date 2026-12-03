# A-T5 Safe state

Requirement: A-R5

**Method:** Stop the command stream; send the software E-stop; press the physical E-stop button.

**Pass if:** Below 1° within 1 s after the command timeout; software E-stop levels and locks; the button cuts servo power and sets is_e_stop.

## Inputs

Real platform on USB, firmware flashed, servo power and E-stop button connected.
Close the bridge and every serial monitor first. Needs `pip install pyserial`.

```
python run_test.py A-T5
```

The test acts as the laptop (HostState `playing`, mode `simple`) and runs 3 parts:

1. Tilts to `tilt_deg`, stops TargetTilt, measures the time from the command timeout to level.
2. Tilts again, sends `e_stop`, keeps sending targets: the plate must level and stay level. Then `clear_e_stop`.
3. Asks you to press the button: checks `is_e_stop`, that `clear_e_stop` is refused while pressed, asks you if the servos are limp, then asks you to release it.

`a_t5.json` (all editable):

| Key | Meaning |
| --- | --- |
| `port` | Serial port of the ESP32, e.g. `COM4` |
| `eye_check` | `true`: the IMU is not used. The test reads the angle the firmware commands (`applied_tilt_*`) and asks you to confirm what the plate really did. `false`: the IMU (`tilt_*`) is measured |
| `eye_settle_s` | With `eye_check`: wait this long after a tilt, so the servos reach the commanded angle before you look |
| `tilt_deg` | Target tilt [x, y] before the timeout and the software E-stop |
| `tilted_deg` | The plate counts as tilted above this angle |
| `level_deg` | "Level" = both axes below this (A-R5: 1°) |
| `level_within_s` | Time allowed to become level (A-R5: 1 s) |
| `stay_level_s` | After that, the plate must stay level this long |
| `command_timeout_s` | COMMAND_TIMEOUT_MS of IF-02 (0.2 s) |
| `lock_check_s` | How long the software E-stop must hold while targets keep coming |
| other `*_wait_s` | Waiting times; make them longer on a slow setup |
