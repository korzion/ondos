#include "game_manager/game_id.h"

#include <array>
#include <cmath>
#include <ctime>
#include <stdexcept>

namespace ondos::control_station {
namespace {

constexpr std::size_t kGameIdBufferSize = 32;  // "YYYYMMDD-HHMMSS" and its terminating zero, with room to spare

std::tm local_time(std::int64_t second) {
  const auto time = static_cast<std::time_t>(second);
  std::tm local{};
#ifdef _WIN32
  if (localtime_s(&local, &time) != 0) {
    throw std::runtime_error("game_id: the local time is not available");
  }
#else
  if (localtime_r(&time, &local) == nullptr) {
    throw std::runtime_error("game_id: the local time is not available");
  }
#endif
  return local;
}

}  // namespace

std::int64_t next_game_id_second(double now_s, std::optional<std::int64_t> last_second) {
  const auto second = static_cast<std::int64_t>(std::floor(now_s));
  if (!last_second || second > *last_second) {
    return second;
  }
  return *last_second + 1;
}

std::string make_game_id(std::int64_t second) {
  const std::tm local = local_time(second);
  std::array<char, kGameIdBufferSize> text{};
  const std::size_t length = std::strftime(text.data(), text.size(), "%Y%m%d-%H%M%S", &local);
  return std::string(text.data(), length);
}

}  // namespace ondos::control_station
