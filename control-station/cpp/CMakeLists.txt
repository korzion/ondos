# control-station/cpp: the C++ part of E · Control Station (docs/porting/PORTING.md, section 13).
# ondos_control_station_fixtures: the stand-ins for other modules that the E tests use (PretendPlatform, GameWorld).
# It links ondos::shared only. The program that uses it links ondos::shared_runtime, and the tests link
# ondos::shared_fakes, never both: they define the same functions.

add_library(ondos_control_station_fixtures STATIC
  fixtures/game_world.cpp
  fixtures/pretend_platform.cpp
  fixtures/timer_period.cpp)
add_library(ondos::control_station_fixtures ALIAS ondos_control_station_fixtures)
target_include_directories(ondos_control_station_fixtures PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_control_station_fixtures PUBLIC ondos::shared)
ondos_target_settings(ondos_control_station_fixtures)

ondos_add_gtest(ondos_control_station_tests
  tests/game_world_test.cpp
  tests/game_world_comparison_test.cpp
  tests/pretend_platform_test.cpp
  tests/pretend_platform_comparison_test.cpp)
target_link_libraries(ondos_control_station_tests PRIVATE
  ondos::control_station_fixtures ondos::shared_fakes)
target_compile_definitions(ondos_control_station_tests PRIVATE
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_INTERFACES_DIR="${PROJECT_SOURCE_DIR}/shared/interfaces")

# ondos_program_support: what the background programs of E share in main() (broker address, stop on a signal). It
# links ondos::shared only; the program links ondos::shared_runtime, the tests ondos::shared_fakes.

add_library(ondos_program_support STATIC program_support/program_support.cpp)
add_library(ondos::program_support ALIAS ondos_program_support)
target_include_directories(ondos_program_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_program_support PUBLIC ondos::shared)
ondos_target_settings(ondos_program_support)

# ondos_recorder: the Recorder class and its parts (#325). It links ondos::shared only. The recorder program links
# ondos::shared_runtime; the tests need no bus, only the fake EventLoop that program_support names.

add_library(ondos_recorder STATIC
  recorder/git_commit.cpp
  recorder/recorder.cpp
  recorder/retained_cache.cpp)
add_library(ondos::recorder ALIAS ondos_recorder)
target_include_directories(ondos_recorder PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_recorder PUBLIC ondos::shared)
ondos_target_settings(ondos_recorder)

add_executable(recorder recorder/main.cpp)
target_link_libraries(recorder PRIVATE ondos::recorder ondos::program_support ondos::shared_runtime)
ondos_target_settings(recorder)

ondos_add_gtest(ondos_recorder_tests
  tests/recorder_test.cpp
  tests/recorder_comparison_test.cpp
  tests/recorder_helpers_test.cpp
  tests/recorded_patterns_test.cpp)
target_link_libraries(ondos_recorder_tests PRIVATE ondos::recorder ondos::program_support ondos::shared_fakes)
target_compile_definitions(ondos_recorder_tests PRIVATE
  ONDOS_INTERFACES_DIR="${PROJECT_SOURCE_DIR}/shared/interfaces"
  ONDOS_E_T7_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/E-T7"
  ONDOS_IF09_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/shared/cpp/tests/golden/if09")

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
