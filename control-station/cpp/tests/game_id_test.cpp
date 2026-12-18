// Unit tests of the game_id rules (D4, #170).
#include "game_manager/game_id.h"

#include <gtest/gtest.h>

#include <ctime>

namespace ondos::control_station {
namespace {

constexpr int kTmYearOffset = 1900;

TEST(GameId, IsTheLocalTimeOfTheSecond) {
  std::tm local{};
  local.tm_year = 2026 - kTmYearOffset;
  local.tm_mon = 10;  // November
  local.tm_mday = 3;
  local.tm_hour = 14;
  local.tm_min = 5;
  local.tm_sec = 0;
  local.tm_isdst = -1;
  EXPECT_EQ(make_game_id(static_cast<std::int64_t>(std::mktime(&local))), "20261103-140500");
}

TEST(GameId, TheFirstIdIsTheCurrentSecond) { EXPECT_EQ(next_game_id_second(100.9, std::nullopt), 100); }

TEST(GameId, ALaterSecondIsUsedAsItIs) { EXPECT_EQ(next_game_id_second(105.2, 100), 105); }

TEST(GameId, TheSameSecondMovesOnByOne) {  // #170: two games in one second get different ids
  EXPECT_EQ(next_game_id_second(100.5, 100), 101);
  EXPECT_EQ(next_game_id_second(100.7, 101), 102);
}

TEST(GameId, AClockSetBackStillGivesANewId) { EXPECT_EQ(next_game_id_second(90.0, 100), 101); }

}  // namespace
}  // namespace ondos::control_station
