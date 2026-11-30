#include "LogFormat.h"

#include <cstdio>

namespace ondos {

namespace {

size_t finish(int written, char* out, size_t capacity) {
  if (written < 0) {
    out[0] = '\0';
    return 0;
  }
  return static_cast<size_t>(written) < capacity ? static_cast<size_t>(written) : capacity - 1;
}

}  // namespace

size_t formatRx(char* out, size_t capacity, uint16_t seq, uint32_t t_us, float tilt_x_deg, float tilt_y_deg,
                bool is_calibrated) {
  if (out == nullptr || capacity == 0) {
    return 0;
  }
  const int written = std::snprintf(out, capacity, "rx,%u,%lu,%.2f,%.2f,%u", static_cast<unsigned>(seq),
                                    static_cast<unsigned long>(t_us), static_cast<double>(tilt_x_deg),
                                    static_cast<double>(tilt_y_deg), is_calibrated ? 1u : 0u);
  return finish(written, out, capacity);
}

size_t formatAck(char* out, size_t capacity, const char* command, uint32_t t_us) {
  if (out == nullptr || capacity == 0) {
    return 0;
  }
  const int written = std::snprintf(out, capacity, "ok,%s,%lu", command, static_cast<unsigned long>(t_us));
  return finish(written, out, capacity);
}

size_t formatError(char* out, size_t capacity, const char* word) {
  if (out == nullptr || capacity == 0) {
    return 0;
  }
  return finish(std::snprintf(out, capacity, "err,%s", word), out, capacity);
}

size_t formatReady(char* out, size_t capacity, const char* mac) {
  if (out == nullptr || capacity == 0) {
    return 0;
  }
  return finish(std::snprintf(out, capacity, "ready,%s", mac), out, capacity);
}

}  // namespace ondos
