# The run_test executable of a module (#259, PORTING.md section 10): `run_test <TEST-ID>` with the same PASS/FAIL
# output as the Python runners.
#
#   ondos_add_run_test(vision_run_test
#     MODULE_DIR "${PROJECT_SOURCE_DIR}/vision"   # holds fixtures/<TEST-ID>/
#     SOURCES run_test.cpp
#     [BUS]                                       # the test uses require_broker, play_fixture or observe
#     [TESTS C-T1 C-T2 ...])                      # requirement tests that ctest runs
#
# The executable is called run_test in the module's build folder. ONDOS_MODULE_DIR is the module folder, for
# `ondos::TestSuite suite(ONDOS_MODULE_DIR)`. Each test in TESTS becomes the ctest test "<target>:<TEST-ID>"; exit code 3
# ("needs hardware") shows as skipped, never as passed (PORTING.md section 11).

function(ondos_add_run_test target)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "BUS" "MODULE_DIR" "SOURCES;TESTS")
  if(NOT ARG_MODULE_DIR)
    message(FATAL_ERROR "ondos_add_run_test(${target}): MODULE_DIR is required")
  endif()
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "ondos_add_run_test(${target}): SOURCES is required")
  endif()

  add_executable(${target} ${ARG_SOURCES})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME run_test)
  target_compile_definitions(${target} PRIVATE ONDOS_MODULE_DIR="${ARG_MODULE_DIR}")
  if(ARG_BUS)
    target_link_libraries(${target} PRIVATE ondos::testing_bus)
  else()
    target_link_libraries(${target} PRIVATE ondos::testing)
  endif()
  ondos_target_settings(${target})

  foreach(test_id IN LISTS ARG_TESTS)
    add_test(NAME "${target}:${test_id}" COMMAND ${target} ${test_id})
    set_tests_properties("${target}:${test_id}" PROPERTIES SKIP_RETURN_CODE 3)
  endforeach()
endfunction()
