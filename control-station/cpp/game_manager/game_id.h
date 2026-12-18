// game_id: the time the game entered ready, YYYYMMDD-HHMMSS (D4).
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace ondos::control_station {

// The second a new game_id stands for: now, or one second after the last id when now is not later (#170).
// Section 4.4 needs a new game_id on every entry into ready, and IF-05 has one-second resolution.
// ASSUMPTION (#170): with three or more games in one second, or with the laptop clock set back, the id can be a few
// seconds ahead of the clock, so it is then not exactly the time the game entered ready. After a GameManager restart
// the id starts from the clock again (the restored game_id is not used); if the clock was set back, an old id can
// repeat, and the Recorder's "-2" file rule covers that.
std::int64_t next_game_id_second(double now_s, std::optional<std::int64_t> last_second);

// Local time of the laptop, as the example 20261103-140500 suggests.
std::string make_game_id(std::int64_t second);

}  // namespace ondos::control_station
