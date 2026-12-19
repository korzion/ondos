// Vision's own file of variable values (bus fix 3: cs/variables is no longer retained, so each module keeps its
// values in its own config file and loads them at start). It replaces the fixtures/real-plate/variables.jsonl
// workflow of the Python version. The format is {"vision": {name: value, ...}}.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// Applies the saved values to variables, with the same checks as a cs/variables/vision message. A missing file is no
// problem: the values stay and nothing is returned. Returns a warning for the log when the file cannot be read, is
// not JSON, has the wrong shape or holds a value of the wrong type (then nothing is applied), and when a value was
// limited or a name is not a Vision variable (then the other values are applied).
std::optional<std::string> load_variables_file(const std::filesystem::path& file, VisionVariables& variables);

// Writes every value to a temporary file next to the file and renames it over the old one, so a crash never leaves
// half a file; creates the folder when it is missing. Returns a warning for the log when it fails; Vision goes on with
// the values it has.
std::optional<std::string> save_variables_file(const std::filesystem::path& file, const VisionVariables& variables);

}  // namespace ondos::vision
