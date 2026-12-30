# A Tilting Platform, C++ side (docs/porting/PORTING.md, row A): the platform bridge between the ESP32's serial port and
# the MQTT bus. ondos_bridge_core is everything except main() and the real serial port, so the tests need neither.
# The core links only ondos::shared; a program or test adds the runtime or the fakes after it (GNU ld resolves from left
# to right).

# Imported targets are visible only in the folder that found them, so the libraries of shared/cpp are found here again.
find_package(asio CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-mosquitto CONFIG REQUIRED)

set(ONDOS_BRIDGE_DEFAULT_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/config/bridge_config.json")
get_filename_component(ONDOS_BRIDGE_FIXTURES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures" ABSOLUTE)  # no ".." left

add_library(ondos_bridge_core STATIC
  bridge/board_link.cpp
  bridge/bridge_options.cpp
  bridge/command_replies.cpp
  bridge/frame_reader.cpp
  bridge/game_state_gate.cpp
  bridge/glove_injector.cpp
  bridge/mqtt_handler.cpp
  bridge/packets.cpp
  bridge/platform_bridge.cpp
  bridge/variables.cpp
  bridge/variables_file.cpp)
add_library(ondos::bridge_core ALIAS ondos_bridge_core)
target_include_directories(ondos_bridge_core PUBLIC bridge)
target_link_libraries(ondos_bridge_core PUBLIC ondos::shared)
target_compile_definitions(ondos_bridge_core PRIVATE ONDOS_BRIDGE_DEFAULT_CONFIG="${ONDOS_BRIDGE_DEFAULT_CONFIG}")
ondos_target_settings(ondos_bridge_core)

add_executable(platform_bridge bridge/main.cpp bridge/serial_port_link.cpp)
target_link_libraries(platform_bridge PRIVATE
  ondos::bridge_core ondos::shared_serial ondos::shared_runtime asio::asio)
if(WIN32)
  target_compile_definitions(platform_bridge PRIVATE _WIN32_WINNT=0x0A00)  # Windows 10, for Asio
endif()
ondos_target_settings(platform_bridge)
ondos_station_program(platform_bridge)

ondos_add_gtest(ondos_bridge_tests
  tests/board_link_test.cpp
  tests/bridge_options_test.cpp
  tests/command_replies_test.cpp
  tests/comparison/comparison_test.cpp
  tests/frame_reader_test.cpp
  tests/game_state_gate_test.cpp
  tests/glove_injector_test.cpp
  tests/packets_test.cpp
  tests/platform_bridge_test.cpp
  tests/variables_file_test.cpp
  tests/variables_test.cpp)
target_link_libraries(ondos_bridge_tests PRIVATE ondos::bridge_core ondos::shared_fakes)
target_compile_definitions(ondos_bridge_tests PRIVATE
  ONDOS_BRIDGE_DEFAULT_CONFIG="${ONDOS_BRIDGE_DEFAULT_CONFIG}"
  ONDOS_BRIDGE_FIXTURES_DIR="${ONDOS_BRIDGE_FIXTURES_DIR}"
  ONDOS_BRIDGE_GOLDEN_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/bridge/python_bridge_golden.json")

# pretend_esp32 (#291): dev tool standing in for the platform ESP32 over TCP (IF-02 frames).
add_library(ondos_pretend_esp32_core STATIC
  pretend_esp32/pretend_board.cpp
  pretend_esp32/pretend_options.cpp
  pretend_esp32/pretend_platform.cpp)
add_library(ondos::pretend_esp32_core ALIAS ondos_pretend_esp32_core)
target_include_directories(ondos_pretend_esp32_core PUBLIC pretend_esp32)
target_link_libraries(ondos_pretend_esp32_core PUBLIC ondos::bridge_core asio::asio)
if(WIN32)
  target_compile_definitions(ondos_pretend_esp32_core PUBLIC _WIN32_WINNT=0x0A00)  # Windows 10, for Asio
endif()
ondos_target_settings(ondos_pretend_esp32_core)

add_executable(pretend_esp32 pretend_esp32/main.cpp)
target_link_libraries(pretend_esp32 PRIVATE ondos::pretend_esp32_core)
ondos_target_settings(pretend_esp32)

ondos_add_gtest(ondos_pretend_esp32_tests
  tests/pretend_board_test.cpp
  tests/pretend_esp32_comparison_test.cpp
  tests/pretend_options_test.cpp
  tests/pretend_platform_test.cpp)
target_link_libraries(ondos_pretend_esp32_tests PRIVATE ondos::pretend_esp32_core)
target_compile_definitions(ondos_pretend_esp32_tests PRIVATE
  ONDOS_PRETEND_ESP32_GOLDEN_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/pretend_esp32/python_pretend_esp32_golden.json")

# The parts of the A requirement tests (run_test/, #293) that need no broker and no bridge.
add_library(ondos_platform_requirement_tests STATIC
  run_test/glove_checks.cpp
  run_test/state_checks.cpp
  run_test/target_checks.cpp)
target_include_directories(ondos_platform_requirement_tests PUBLIC run_test)
target_link_libraries(ondos_platform_requirement_tests PUBLIC ondos::testing)
ondos_target_settings(ondos_platform_requirement_tests)

# run_test <TEST-ID>; the inputs are in tilting-platform/fixtures/<TEST-ID>/. A-T2, A-T3 and A-T4 are not in TESTS:
# they need a broker and the board (or pretend_esp32), which ctest does not start.
ondos_add_run_test(tilting_platform_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/tilting-platform"
  SOURCES
    run_test.cpp
    run_test/a_t2.cpp
    run_test/a_t3.cpp
    run_test/a_t4.cpp
    run_test/bridge_process.cpp
    run_test/laptop_stand_in.cpp
  BUS)
target_link_libraries(tilting_platform_run_test PRIVATE
  ondos_platform_requirement_tests ondos_launcher_parts ondos::shared_runtime)
add_dependencies(tilting_platform_run_test platform_bridge)
target_compile_definitions(tilting_platform_run_test PRIVATE
  ONDOS_BRIDGE_EXECUTABLE="$<TARGET_FILE:platform_bridge>")

ondos_add_gtest(ondos_platform_run_test_tests
  tests/comparison/glove_checks_comparison_test.cpp
  tests/comparison/state_checks_comparison_test.cpp
  tests/comparison/target_checks_comparison_test.cpp
  tests/glove_checks_test.cpp
  tests/state_checks_test.cpp
  tests/target_checks_test.cpp)
target_link_libraries(ondos_platform_run_test_tests PRIVATE ondos_platform_requirement_tests)
target_compile_definitions(ondos_platform_run_test_tests PRIVATE
  ONDOS_GLOVE_CHECKS_GOLDEN_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/glove_checks/python_glove_checks_golden.json"
  ONDOS_STATE_CHECKS_GOLDEN_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/state_checks/python_state_checks_golden.json"
  ONDOS_TARGET_CHECKS_GOLDEN_FILE="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/target_checks/python_target_checks_golden.json"
  ONDOS_A_T2_FIXTURE_FILE="${ONDOS_BRIDGE_FIXTURES_DIR}/A-T2/glove_data.json"
  ONDOS_A_T3_CASES_FILE="${ONDOS_BRIDGE_FIXTURES_DIR}/A-T3/cases.json")
