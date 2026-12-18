// Symmetric bounds shared by PIDController and OutputShaper.
#pragma once

#include <algorithm>

namespace ondos::auto_controller {

// Limits value to the range [-bound, +bound].
inline double clamp_symmetric(double value, double bound) {
  return std::max(-bound, std::min(bound, value));
}

}  // namespace ondos::auto_controller
