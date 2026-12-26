# glove-controller/cpp: the C++ part of B · Glove Controller (docs/porting/PORTING.md, section 13).
#
# ondos_glove_controller: offline analyses for B-T1..B-T4 (#294) and the session log (#295), with public headers in
# include/ondos/glove_controller/ included as "ondos/glove_controller/<name>.h".

add_library(ondos_glove_controller STATIC
  src/bt1_analysis.cpp
  src/bt2_analysis.cpp
  src/bt3_analysis.cpp
  src/bt4_analysis.cpp
  src/number_text.cpp
  src/session_log.cpp)
add_library(ondos::glove_controller ALIAS ondos_glove_controller)
target_include_directories(ondos_glove_controller PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
ondos_target_settings(ondos_glove_controller)

# Every public header must compile on its own with our warning settings.
file(GLOB_RECURSE ONDOS_GLOVE_CONTROLLER_HEADERS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/ondos/*.h")
set(ONDOS_GLOVE_CONTROLLER_HEADER_CHECK_SOURCES "")
foreach(header IN LISTS ONDOS_GLOVE_CONTROLLER_HEADERS)
  string(REGEX REPLACE "[/.]" "_" check_name "${header}")
  set(check_source "${CMAKE_CURRENT_BINARY_DIR}/header_check/${check_name}.cpp")
  file(CONFIGURE OUTPUT "${check_source}" CONTENT "#include \"${header}\"\n")
  list(APPEND ONDOS_GLOVE_CONTROLLER_HEADER_CHECK_SOURCES "${check_source}")
endforeach()
add_library(ondos_glove_controller_header_check OBJECT ${ONDOS_GLOVE_CONTROLLER_HEADER_CHECK_SOURCES})
target_link_libraries(ondos_glove_controller_header_check PRIVATE ondos::glove_controller)
ondos_target_settings(ondos_glove_controller_header_check)

# Unit tests and golden comparison tests against the Python analyses (tests/golden/bt_analyses/README.md).
ondos_add_gtest(ondos_glove_controller_tests
  tests/bt1_analysis_test.cpp
  tests/bt2_analysis_test.cpp
  tests/bt3_analysis_test.cpp
  tests/bt4_analysis_test.cpp
  tests/bt_analyses_comparison_test.cpp
  tests/session_log_test.cpp)
target_link_libraries(ondos_glove_controller_tests PRIVATE ondos::glove_controller ondos::shared)
target_compile_definitions(ondos_glove_controller_tests PRIVATE
  ONDOS_BT_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/bt_analyses"
  ONDOS_GLOVE_FIXTURES_DIR="${PROJECT_SOURCE_DIR}/glove-controller/fixtures")

# The B requirement tests (run_test/), one function each, used by run_test and by their comparison test (#295).
add_library(ondos_glove_controller_requirement_tests STATIC
  run_test/b_tests.cpp
  run_test/b_t1.cpp
  run_test/b_t2.cpp
  run_test/b_t3.cpp
  run_test/b_t4.cpp)
target_include_directories(ondos_glove_controller_requirement_tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/run_test")
target_link_libraries(ondos_glove_controller_requirement_tests PUBLIC ondos::glove_controller ondos::testing)
ondos_target_settings(ondos_glove_controller_requirement_tests)

# run_test <TEST-ID>; the inputs are in glove-controller/fixtures/<TEST-ID>/.
ondos_add_run_test(glove_controller_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/glove-controller"
  SOURCES run_test.cpp
  TESTS B-T1 B-T2 B-T3 B-T4)
target_link_libraries(glove_controller_run_test PRIVATE ondos_glove_controller_requirement_tests)

# Comparison test against glove-controller/run_test.py (tests/golden/run_test/README.md).
ondos_add_gtest(ondos_glove_controller_requirement_test_tests
  run_test/b_test_scenarios.cpp
  run_test/b_tests_comparison_test.cpp)
target_link_libraries(ondos_glove_controller_requirement_test_tests PRIVATE ondos_glove_controller_requirement_tests)
target_compile_definitions(ondos_glove_controller_requirement_test_tests PRIVATE
  ONDOS_GLOVE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_MODULE_DIR="${PROJECT_SOURCE_DIR}/glove-controller")
