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
