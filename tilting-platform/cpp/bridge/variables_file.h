// The bridge's own file of variable values (bus fix 3: cs/variables is no longer retained, so each module keeps its
// values in its own config file and loads them at start). The format is Variables::to_json().
#pragma once

#include <filesystem>

#include "variables.h"

namespace ondos::bridge {

// Applies the saved values to variables. A missing file is no problem (the defaults stay, no warning); a file that
// cannot be read, is not JSON or has the wrong shape is logged and the defaults stay. Each value passes the same
// checks as a value from the bus.
void load_variables_file(const std::filesystem::path& file, Variables& variables);

// Writes the values to a temporary file next to the file and renames it over the old one, so a crash never leaves half
// a file. A failure is logged and does not throw: the bridge goes on with the values it has.
void save_variables_file(const std::filesystem::path& file, const Variables& variables);

}  // namespace ondos::bridge
