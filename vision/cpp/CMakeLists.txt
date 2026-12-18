# vision/cpp: the C++ part of C · Vision (docs/porting/PORTING.md, section 13).
#
# ondos_vision: the parts of Vision, as they are ported. So far the ArUco dictionary of the configuration.

add_library(ondos_vision STATIC aruco_dictionary.cpp)
add_library(ondos::vision ALIAS ondos_vision)
target_include_directories(ondos_vision PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_vision PUBLIC ondos::shared opencv_core opencv_objdetect)
ondos_target_settings(ondos_vision)

# ondos_vision_test_helpers: what the C tests share (#298): the input checks of params.json (input_fields), the maze
# layouts and top-down scenes (maze_layouts), and the synthetic camera frames (camera_frames). Tests only.

add_library(ondos_vision_test_helpers STATIC
  tests/input_fields.cpp
  tests/maze_layouts.cpp
  tests/camera_frames.cpp)
add_library(ondos::vision_test_helpers ALIAS ondos_vision_test_helpers)
target_include_directories(ondos_vision_test_helpers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_test_helpers PUBLIC ondos::vision opencv_core opencv_imgproc opencv_calib3d)
ondos_target_settings(ondos_vision_test_helpers)

ondos_add_gtest(ondos_vision_test_helper_tests
  tests/input_fields_test.cpp
  tests/input_fields_comparison_test.cpp
  tests/test_frames_test.cpp
  tests/test_frames_comparison_test.cpp)
target_link_libraries(ondos_vision_test_helper_tests PRIVATE ondos::vision_test_helpers opencv_imgcodecs)
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json"
  ONDOS_DEMO_MAZE_FILE="${PROJECT_SOURCE_DIR}/shared/mazes/demo.json")
