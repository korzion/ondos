from shared.rules import VARIABLE_RULES

# IF-02
SERIAL_BAUD = 921600
SERIAL_READ_TIMEOUT_S = 0.1   # the reader wakes at least this often, so stop() doesn't wait long
SERIAL_WRITE_TIMEOUT_S = 0.1  # a stuck write gives up after this, so it can't block an e_stop; a Settings frame needs < 1 ms

# The configuration keys the bridge owns: platform (A.7) and glove (B.7).
BRIDGE_KEYS = ("platform", "glove")

# Rule of every bridge variable by name: type, default, min, max, step, is_live and description from
# shared/interfaces/variables.json (fix 5, #280). The rules themselves, not a copy.
VARIABLES_range = {name: rule for key in BRIDGE_KEYS for name, rule in VARIABLE_RULES[key].items()}
# TODO: filter_strength default and range are not final; confirm with the glove team (B), see #28 and #391.

# Type name in the shared rules -> Python type
PYTHON_TYPES = {"float": float, "int": int, "bool": bool, "string": str}


def fits_type(value, wanted: str) -> bool:
    """Whether `value` can be used for a variable of type `wanted` ("float", "int", "bool" or "string")."""
    if isinstance(value, bool):           # bool first: True is also an int in Python
        return wanted == "bool"
    if wanted == "float":
        return isinstance(value, (int, float))
    if wanted == "int":
        return isinstance(value, int) or (isinstance(value, float) and value.is_integer())
    return isinstance(value, PYTHON_TYPES[wanted])
