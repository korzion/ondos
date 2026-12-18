# vision/cpp: the C++ part of C · Vision (docs/porting/PORTING.md, section 13).
#
# ondos_vision: the parts of Vision, as they are ported: the configuration file, the control variables and their file,
# the command rules, the ArUco dictionary of the configuration and BoardCalibrator.
# Public headers in include/ondos/vision/, included as "ondos/vision/<name>.h".

add_library(ondos_vision STATIC
  src/config_file.cpp
  src/vision_config.cpp
  src/vision_variables.cpp
  src/variables_file.cpp
  src/command_rules.cpp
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
# layouts and top-down scenes (maze_layouts), the synthetic camera frames (camera_frames) and, until the VisionConfig
# of #300, the synthetic plate of vision/tests/synthetic_plate_config.json (plate_config.h). Tests only.

add_library(ondos_vision_test_helpers STATIC
  tests/input_fields.cpp
  tests/maze_layouts.cpp
  tests/camera_frames.cpp)
add_library(ondos::vision_test_helpers ALIAS ondos_vision_test_helpers)
target_include_directories(ondos_vision_test_helpers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_test_helpers PUBLIC ondos::vision opencv_core opencv_imgproc)
target_compile_definitions(ondos_vision_test_helpers INTERFACE
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")
ondos_target_settings(ondos_vision_test_helpers)

ondos_add_gtest(ondos_vision_test_helper_tests
  tests/input_fields_test.cpp
  tests/input_fields_comparison_test.cpp
  tests/test_frames_test.cpp
  tests/test_frames_comparison_test.cpp)
target_link_libraries(ondos_vision_test_helper_tests PRIVATE ondos::vision_test_helpers opencv_imgcodecs)
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_DEMO_MAZE_FILE="${PROJECT_SOURCE_DIR}/shared/mazes/demo.json")

# Unit tests and the comparison tests of the Vision parts against the Python classes (tests/golden/<part>/README.md).
ondos_add_gtest(ondos_vision_tests
  tests/vision_config_test.cpp
  tests/vision_config_comparison_test.cpp
  tests/vision_variables_test.cpp
  tests/vision_variables_comparison_test.cpp
  tests/variables_file_test.cpp
  tests/command_rules_test.cpp
  tests/command_rules_comparison_test.cpp
  tests/board_calibrator_test.cpp
  tests/board_calibrator_comparison_test.cpp)
target_include_directories(ondos_vision_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_tests PRIVATE ondos::vision opencv_imgproc opencv_imgcodecs)
target_compile_definitions(ondos_vision_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_VISION_CONFIG="${PROJECT_SOURCE_DIR}/vision/config/vision_config.json"
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")
