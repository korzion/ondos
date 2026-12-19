# vision/cpp: the C++ part of C · Vision (docs/porting/PORTING.md, section 13).
#
# ondos_vision: the parts of Vision, as they are ported: the ArUco dictionary of the configuration and BoardCalibrator.
# Public headers in include/ondos/vision/, included as "ondos/vision/<name>.h".

add_library(ondos_vision STATIC
  src/aruco_dictionary.cpp
  src/board_calibrator.cpp)
add_library(ondos::vision ALIAS ondos_vision)
target_include_directories(ondos_vision PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ondos_vision PUBLIC ondos::shared opencv_core opencv_objdetect
  PRIVATE opencv_imgproc opencv_calib3d)
ondos_target_settings(ondos_vision)

# Every public header must compile on its own with our warning settings.
file(GLOB_RECURSE ONDOS_VISION_HEADERS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/ondos/*.h")
set(ONDOS_VISION_HEADER_CHECK_SOURCES "")
foreach(header IN LISTS ONDOS_VISION_HEADERS)
  string(REGEX REPLACE "[/.]" "_" check_name "${header}")
  set(check_source "${CMAKE_CURRENT_BINARY_DIR}/header_check/${check_name}.cpp")
  file(CONFIGURE OUTPUT "${check_source}" CONTENT "#include \"${header}\"\n")
  list(APPEND ONDOS_VISION_HEADER_CHECK_SOURCES "${check_source}")
endforeach()
add_library(ondos_vision_header_check OBJECT ${ONDOS_VISION_HEADER_CHECK_SOURCES})
target_link_libraries(ondos_vision_header_check PRIVATE ondos::vision)
ondos_target_settings(ondos_vision_header_check)

# ondos_vision_test_helpers: what the C tests share (#298): the input checks of params.json (input_fields), the maze
# layouts and top-down scenes (maze_layouts), the synthetic camera frames (camera_frames), Python's random numbers for
# inputs made from a seed (python_random, #301) and, until the VisionConfig of #300, the synthetic plate of
# vision/tests/synthetic_plate_config.json (plate_config.h). Tests only.

add_library(ondos_vision_test_helpers STATIC
  tests/input_fields.cpp
  tests/maze_layouts.cpp
  tests/camera_frames.cpp
  tests/python_random.cpp)
add_library(ondos::vision_test_helpers ALIAS ondos_vision_test_helpers)
target_include_directories(ondos_vision_test_helpers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_test_helpers PUBLIC ondos::vision opencv_core opencv_imgproc)
target_compile_definitions(ondos_vision_test_helpers INTERFACE
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")
ondos_target_settings(ondos_vision_test_helpers)
# The C-T6 game simulation and its synthetic clip (#307).
target_sources(ondos_vision_test_helpers PRIVATE tests/c_t6_simulation.cpp)

# The C requirement tests (run_test/), one function each, used by run_test and by their comparison tests.
add_library(ondos_vision_requirement_tests STATIC
  run_test/test_inputs.cpp
  run_test/c_t2.cpp)
target_include_directories(ondos_vision_requirement_tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/run_test")
target_link_libraries(ondos_vision_requirement_tests PUBLIC ondos::vision_test_helpers ondos::testing)
target_compile_definitions(ondos_vision_requirement_tests PRIVATE ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")
ondos_target_settings(ondos_vision_requirement_tests)

# run_test <TEST-ID>; the inputs are in vision/fixtures/<TEST-ID>/.
ondos_add_run_test(vision_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/vision"
  SOURCES run_test.cpp
  TESTS C-T2)
target_link_libraries(vision_run_test PRIVATE ondos_vision_requirement_tests)

ondos_add_gtest(ondos_vision_requirement_test_tests
  run_test/c_t2_comparison_test.cpp)
target_link_libraries(ondos_vision_requirement_test_tests PRIVATE ondos_vision_requirement_tests)
target_compile_definitions(ondos_vision_requirement_test_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_MODULE_DIR="${PROJECT_SOURCE_DIR}/vision")

ondos_add_gtest(ondos_vision_test_helper_tests
  tests/c_t6_simulation_test.cpp
  tests/c_t6_simulation_comparison_test.cpp
  tests/input_fields_test.cpp
  tests/input_fields_comparison_test.cpp
  tests/python_random_test.cpp
  tests/test_frames_test.cpp
  tests/test_frames_comparison_test.cpp)
target_link_libraries(ondos_vision_test_helper_tests PRIVATE ondos::vision_test_helpers opencv_imgcodecs)
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_C_T6_MAZE_FILE="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T6/maze.json")
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_DEMO_MAZE_FILE="${PROJECT_SOURCE_DIR}/shared/mazes/demo.json")

# Unit tests and the comparison tests of the Vision parts against the Python classes (tests/golden/<part>/README.md).
ondos_add_gtest(ondos_vision_tests
  tests/board_calibrator_test.cpp
  tests/board_calibrator_comparison_test.cpp)
target_include_directories(ondos_vision_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_tests PRIVATE ondos::vision opencv_imgproc opencv_imgcodecs)
target_compile_definitions(ondos_vision_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_VISION_CONFIG="${PROJECT_SOURCE_DIR}/vision/config/vision_config.json"
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")
