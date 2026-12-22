// Numbers as Python prints them with a fixed number of decimals: f"{value:.2f}" and f"{value:+.2f}" (#295). The
// run_test lines of B and the lines of a session log are compared with the Python output, so NaN and infinity are
// written as Python writes them ("nan", "+nan", "inf", "-inf"), not as the C library does.
#pragma once

#include <string>

namespace ondos::glove_controller {

// with_sign: a "+" before a number that is not negative, as the "+" of a Python format.
std::string fixed_text(double value, int decimals, bool with_sign = false);

}  // namespace ondos::glove_controller
