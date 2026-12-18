# control-station/cpp: the C++ part of E · Control Station (docs/porting/PORTING.md, section 13).
# ondos_control_station_fixtures: the stand-ins for other modules that the E tests use (PretendPlatform).
# It links ondos::shared only. The program that uses it links ondos::shared_runtime, and the tests link
# ondos::shared_fakes, never both: they define the same functions.

add_library(ondos_control_station_fixtures STATIC
  fixtures/pretend_platform.cpp)
add_library(ondos::control_station_fixtures ALIAS ondos_control_station_fixtures)
target_include_directories(ondos_control_station_fixtures PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_control_station_fixtures PUBLIC ondos::shared)
ondos_target_settings(ondos_control_station_fixtures)

ondos_add_gtest(ondos_control_station_tests
  tests/pretend_platform_test.cpp
  tests/pretend_platform_comparison_test.cpp)
target_link_libraries(ondos_control_station_tests PRIVATE
  ondos::control_station_fixtures ondos::shared_fakes)
target_compile_definitions(ondos_control_station_tests PRIVATE
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")

# ondos_game_manager: the GameManager class and its rules (#323). It links ondos::shared only. The game_manager
# program links ondos::shared_runtime; the tests need neither the runtime nor the fakes, because GameManager gets its
# clock and its publish function from the caller.

add_library(ondos_game_manager STATIC
  game_manager/game_id.cpp
  game_manager/game_manager.cpp
  game_manager/game_variables.cpp
  game_manager/warning_rules.cpp)
add_library(ondos::game_manager ALIAS ondos_game_manager)
target_include_directories(ondos_game_manager PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_game_manager PUBLIC ondos::shared)
ondos_target_settings(ondos_game_manager)

add_executable(game_manager game_manager/main.cpp)
target_link_libraries(game_manager PRIVATE ondos::game_manager ondos::shared_runtime)
ondos_target_settings(game_manager)

ondos_add_gtest(ondos_game_manager_tests
  tests/game_id_test.cpp
  tests/game_variables_test.cpp
  tests/game_manager_test.cpp
  tests/game_manager_comparison_test.cpp)
target_link_libraries(ondos_game_manager_tests PRIVATE ondos::game_manager)
target_compile_definitions(ondos_game_manager_tests PRIVATE
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
