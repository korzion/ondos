# shared/cpp/launcher: the launcher (#279, IF-03 "Launcher", PORTING.md bus fixes 4 and 6). See README.md.

add_library(ondos_launcher_parts STATIC
  src/launcher_config.cpp
  src/program_command.cpp
  src/retained_topics.cpp
  src/station.cpp
  src/station_client.cpp
  src/station_paths.cpp)
if(WIN32)
  target_sources(ondos_launcher_parts PRIVATE src/child_process_windows.cpp)
else()
  target_sources(ondos_launcher_parts PRIVATE src/child_process_posix.cpp)
endif()
target_include_directories(ondos_launcher_parts PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(ondos_launcher_parts
  PUBLIC ondos::shared
  PRIVATE unofficial::mosquitto::mosquitto)
ondos_target_settings(ondos_launcher_parts)

add_executable(launcher src/main.cpp)
target_link_libraries(launcher PRIVATE ondos_launcher_parts)
ondos_target_settings(launcher)
ondos_station_program(launcher)

# Unit tests. ChildProcess starts cmake -E, which every build machine has, and the spawner helper, which starts
# another program as tsx and Electron do. StationClient runs against a broker of its own (TestBroker, skipped
# without the mosquitto program).
add_executable(ondos_launcher_spawner tests/spawner.cpp)
ondos_target_settings(ondos_launcher_spawner)

ondos_add_gtest(ondos_launcher_tests
  tests/child_process_test.cpp
  tests/launcher_config_test.cpp
  tests/program_command_test.cpp
  tests/retained_topics_test.cpp
  tests/station_client_test.cpp
  ${PROJECT_SOURCE_DIR}/shared/cpp/tests/runtime/test_broker.cpp)
target_include_directories(ondos_launcher_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/tests"
  "${PROJECT_SOURCE_DIR}/shared/cpp/tests/runtime")
target_link_libraries(ondos_launcher_tests PRIVATE ondos_launcher_parts unofficial::mosquitto::mosquitto asio::asio)
add_dependencies(ondos_launcher_tests ondos_launcher_spawner)
target_compile_definitions(ondos_launcher_tests PRIVATE
  ONDOS_INTERFACES_DIR="${PROJECT_SOURCE_DIR}/shared/interfaces"
  ONDOS_CMAKE_EXECUTABLE="${CMAKE_COMMAND}"
  ONDOS_SPAWNER_EXECUTABLE="$<TARGET_FILE:ondos_launcher_spawner>"
  ONDOS_MOSQUITTO_EXECUTABLE="${ONDOS_MOSQUITTO_EXECUTABLE}")
if(WIN32)
  target_compile_definitions(ondos_launcher_tests PRIVATE _WIN32_WINNT=0x0A00)  # Windows 10, for Asio
endif()
