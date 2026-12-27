#include "ondos/glove_controller/number_text.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

namespace ondos::glove_controller {

std::string fixed_text(double value, int decimals, bool with_sign) {
  if (std::isnan(value)) {
    return with_sign ? "+nan" : "nan";  // Python drops the sign of a NaN
  }
  if (std::isinf(value)) {
    return value < 0 ? "-inf" : (with_sign ? "+inf" : "inf");
  }
  const char* format = with_sign ? "%+.*f" : "%.*f";
  const int size = std::snprintf(nullptr, 0, format, decimals, value);
  std::vector<char> text(static_cast<std::size_t>(size) + 1);
  std::snprintf(text.data(), text.size(), format, decimals, value);
  return std::string(text.data(), static_cast<std::size_t>(size));
}

}  // namespace ondos::glove_controller
