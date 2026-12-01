# IF-02
SERIAL_BAUD = 921600
SERIAL_READ_TIMEOUT_S = 0.1   # the reader wakes at least this often, so stop() and port switches don't wait long
SERIAL_WRITE_TIMEOUT_S = 0.1  # a stuck write gives up after this, so it can't block an e_stop; a Settings frame needs < 1 ms

VARIABLES_range = {
    # Defaults and hard limits match the firmware (PlatformSettings, HW_MAX_* and MIN_TILT_SPEED_DEG_S in PlatformController.h).
    # Descriptions are from the design document: A.7 (platform) and B.7 (glove).
    "max_tilt_deg": {
        "type": float, "min": 0.0, "max": 15.0, "default": 12.0, "step": 0.5, "choices": None, "is_live": True,
        "description": "Maximum allowed platform tilt angle.",
    },
    "max_tilt_speed_deg_s": {
        "type": float, "min": 20.0, "max": 120.0, "default": 60.0, "step": 5.0, "choices": None, "is_live": True,
        "description": "Maximum platform tilt speed.",
    },
    "glove_gain": {
        "type": float, "min": 0, "max": 3.0, "default": 1.0, "step": 0.1, "choices": None, "is_live": True,
        "description": "Controls the sensitivity of platform response to glove movements.",
    },
    "glove_deadzone_deg": {
        "type": float, "min": 0, "max": 10.0, "default": 1.5, "step": 0.1, "choices": None, "is_live": True,
        "description": "Minimum glove angle required to generate platform movement.",
    },
    "is_vibration_enabled": {
        "type": bool, "min": None, "max": None, "default": True, "step": None, "choices": None, "is_live": True,
        "description": "Toggles haptic feedback on/off.",
    },
    "vibration_intensity_pct": {
        "type": int, "min": 0, "max": 100, "default": 100, "step": 1, "choices": None, "is_live": True,
        "description": "Master volume for vibration strength.",
    },
    "filter_strength": {
        # TEMPORARY range 0-1 (a smoothing factor; default 1.0, step 0.05), noted in #28.
        # TODO: confirm the final default and range with the glove team (B).
        "type": float, "min": 0.0, "max": 1.0, "default": 1.0, "step": 0.05, "choices": None, "is_live": True,
        "description": "Smoothing factor for IMU noise.",
    },
    "serial_port": {
        # default and choices depend on the ports found at runtime, so they are not fixed here
        "type": str, "min": None, "max": None, "default": None, "step": None, "choices": None, "is_live": True,
        "description": "Serial port of the ESP32; the bridge reopens the port when it changes.",
    },
}

def fits_type(value, wanted) -> bool:
    if isinstance(value, bool):           # bool first: True is also an int in Python
        return wanted is bool
    if wanted is float:
        return isinstance(value, (int, float))
    if wanted is int:
        return isinstance(value, int) or (isinstance(value, float) and value.is_integer())
    return isinstance(value, wanted)
