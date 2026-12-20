# auto-controller/cpp: C++ runtime and training-data port (docs/porting/PORTING.md, section 13).

add_library(ondos_auto_controller STATIC
  src/action_scaling.cpp
  src/ai_controller.cpp
  src/auto_controller_app.cpp
  src/observation_builder.cpp
  src/observation_scales.cpp
  src/output_shaper.cpp
  src/pid_controller.cpp
  src/recording_reader.cpp)
add_library(ondos::auto_controller ALIAS ondos_auto_controller)
target_include_directories(ondos_auto_controller PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ondos_auto_controller PUBLIC ondos::shared)
ondos_target_settings(ondos_auto_controller)

# Every public header must compile on its own with our warning settings.
file(GLOB_RECURSE ONDOS_AUTO_CONTROLLER_HEADERS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/ondos/*.h")
set(ONDOS_AUTO_CONTROLLER_HEADER_CHECK_SOURCES "")
foreach(header IN LISTS ONDOS_AUTO_CONTROLLER_HEADERS)
  string(REGEX REPLACE "[/.]" "_" check_name "${header}")
  set(check_source "${CMAKE_CURRENT_BINARY_DIR}/header_check/${check_name}.cpp")
  file(CONFIGURE OUTPUT "${check_source}" CONTENT "#include \"${header}\"\n")
  list(APPEND ONDOS_AUTO_CONTROLLER_HEADER_CHECK_SOURCES "${check_source}")
endforeach()
add_library(ondos_auto_controller_header_check OBJECT ${ONDOS_AUTO_CONTROLLER_HEADER_CHECK_SOURCES})
target_link_libraries(ondos_auto_controller_header_check PRIVATE ondos::auto_controller)
ondos_target_settings(ondos_auto_controller_header_check)

set(ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/config/auto_controller_config.json")

add_executable(auto_controller main.cpp)
target_link_libraries(auto_controller PRIVATE
  ondos::auto_controller
  ondos::shared_runtime)
target_compile_definitions(auto_controller PRIVATE
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models"
  ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG="${ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG}")
ondos_target_settings(auto_controller)

# Unit tests and the comparison tests with the Python classes (tests/golden/<part>/README.md).
ondos_add_gtest(ondos_auto_controller_tests
  tests/action_scaling_test.cpp
  tests/ai_controller_test.cpp
  tests/ai_controller_comparison_test.cpp
  tests/auto_controller_app_test.cpp
  tests/auto_controller_app_comparison_test.cpp
  tests/observation_builder_test.cpp
  tests/observation_comparison_test.cpp
  tests/output_shaper_test.cpp
  tests/pid_controller_test.cpp
  tests/pid_comparison_test.cpp
  tests/recording_reader_test.cpp
  tests/recording_reader_comparison_test.cpp)
target_include_directories(ondos_auto_controller_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_auto_controller_tests PRIVATE ondos::auto_controller)
target_compile_definitions(ondos_auto_controller_tests PRIVATE
  ONDOS_APP_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/app"
  ONDOS_MLP_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/mlp"
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models"
  ONDOS_OBSERVATION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/observation"
  ONDOS_PID_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/pid"
  ONDOS_RECORDING_READER_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/recording_reader"
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")

# run_test <TEST-ID>; the inputs are in auto-controller/fixtures/<TEST-ID>/.
ondos_add_run_test(auto_controller_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/auto-controller"
  SOURCES
    run_test.cpp
    run_test/d_t3.cpp
  BUS
  TESTS D-T5 D-T6)
target_include_directories(auto_controller_run_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(auto_controller_run_test PRIVATE ondos::auto_controller)
target_compile_definitions(auto_controller_run_test PRIVATE
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models")
