# vision/cpp: the C++ part of C · Vision (docs/porting/PORTING.md, section 13).
#
# ondos_vision: the parts of Vision, as they are ported: the configuration file, the control variables and their file,
# the command rules (#300), the ArUco dictionary of the configuration, BoardCalibrator, FrameGrabber with the clip
# files (#299), BallState, PathPlanner, BallTracker with the HSV colour range and EventDetector (#303, #304), and
# EditDetector, EditStateFlow and EditMonitor (#305), MazeReader and MazeScanPath (#302), and VisionNode with FrameStats,
# CpuMeter and the command line of the program (#300), and OverlayRenderer (#306).
# Public headers in include/ondos/vision/, included as "ondos/vision/<name>.h". It links neither the real runtime nor
# the fakes: the program or test chooses (shared/cpp/CMakeLists.txt).

find_package(Threads REQUIRED)  # FrameGrabber's camera thread

add_library(ondos_vision STATIC
  src/config_file.cpp
  src/vision_config.cpp
  src/vision_variables.cpp
  src/variables_file.cpp
  src/command_rules.cpp
  src/aruco_dictionary.cpp
  src/board_calibrator.cpp
  src/camera_reader.cpp
  src/camera_search.cpp
  src/clip_reader.cpp
  src/clip_writer.cpp
  src/frame_grabber.cpp
  src/usb_camera.cpp
  src/path_planner.cpp
  src/event_detector.cpp
  src/hsv_range.cpp
  src/ball_tracker.cpp
  src/edit_detector.cpp
  src/edit_monitor.cpp
  src/edit_state_flow.cpp
  src/maze_reader.cpp
  src/maze_scan_path.cpp
  src/frame_stats.cpp
  src/cpu_meter.cpp
  src/overlay_renderer.cpp
  src/vision_node.cpp
  src/vision_node_inputs.cpp
  src/command_line.cpp)
add_library(ondos::vision ALIAS ondos_vision)
target_include_directories(ondos_vision PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ondos_vision PUBLIC ondos::shared opencv_core opencv_objdetect opencv_videoio
  PRIVATE opencv_imgproc opencv_imgcodecs opencv_calib3d Threads::Threads)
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
# inputs made from a seed (python_random, #301), the clip folders of the clip tests (clip_helpers, #299), the C-T1
# sheet and its simulated clips (c_t1_sheet, c_t1_simulation, #307) and, until the VisionConfig of #300, the synthetic
# plate of vision/tests/synthetic_plate_config.json (plate_config.h). Tests only.

add_library(ondos_vision_test_helpers STATIC
  tests/input_fields.cpp
  tests/maze_layouts.cpp
  tests/camera_frames.cpp
  tests/python_random.cpp
  tests/clip_helpers.cpp
  tests/c_t1_sheet.cpp
  tests/c_t1_simulation.cpp)
add_library(ondos::vision_test_helpers ALIAS ondos_vision_test_helpers)
target_include_directories(ondos_vision_test_helpers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_test_helpers PUBLIC ondos::vision opencv_core opencv_imgproc opencv_imgcodecs)
target_compile_definitions(ondos_vision_test_helpers INTERFACE
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")
ondos_target_settings(ondos_vision_test_helpers)
# The C-T6 game simulation and its synthetic clip (#307).
target_sources(ondos_vision_test_helpers PRIVATE tests/c_t6_simulation.cpp)

# vision: the Vision program (main.cpp), started by the launcher.
add_executable(vision main.cpp)
target_link_libraries(vision PRIVATE ondos::vision ondos::shared_runtime)
target_compile_definitions(vision PRIVATE
  ONDOS_VISION_DEFAULT_CONFIG="${PROJECT_SOURCE_DIR}/vision/config/vision_config.json"
  ONDOS_DEFAULT_MAZE_FILES_DIR="${PROJECT_SOURCE_DIR}/shared/mazes")
ondos_target_settings(vision)
ondos_station_program(vision)

# The C requirement tests (run_test/), one function each, used by run_test and by their comparison tests.
add_library(ondos_vision_requirement_tests STATIC
  run_test/test_inputs.cpp
  run_test/clip_run.cpp
  run_test/hand_clip.cpp
  run_test/c_t1.cpp
  run_test/c_t2.cpp
  run_test/c_t3.cpp
  run_test/c_t4.cpp
  run_test/c_t5.cpp
  run_test/c_t6.cpp
  run_test/c_t7.cpp
  run_test/c_t8.cpp
  run_test/c_t9.cpp
  run_test/c_t9_clip.cpp)
target_include_directories(ondos_vision_requirement_tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/run_test")
target_link_libraries(ondos_vision_requirement_tests PUBLIC ondos::vision_test_helpers ondos::testing)
target_compile_definitions(ondos_vision_requirement_tests PRIVATE ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")
ondos_target_settings(ondos_vision_requirement_tests)

# run_test <TEST-ID>; the inputs are in vision/fixtures/<TEST-ID>/.
set(ONDOS_VISION_CTEST_IDS C-T2 C-T3 C-T7)
# These play clips through VisionNode in real time (C-T1 also measures how fast the frames are processed).
set(ONDOS_VISION_REAL_TIME_CTEST_IDS C-T1 C-T4 C-T5 C-T6 C-T8 C-T9)
if(NOT ONDOS_SANITIZE)
  # The sanitizers slow Vision down several times, so it falls behind the clip. ctest runs these tests in the builds
  # without them; the tests on the fakes below run their code in every build.
  list(APPEND ONDOS_VISION_CTEST_IDS ${ONDOS_VISION_REAL_TIME_CTEST_IDS})
endif()
ondos_add_run_test(vision_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/vision"
  SOURCES run_test.cpp
  TESTS ${ONDOS_VISION_CTEST_IDS})
if(NOT ONDOS_SANITIZE)
  list(TRANSFORM ONDOS_VISION_REAL_TIME_CTEST_IDS PREPEND "vision_run_test:"
    OUTPUT_VARIABLE ONDOS_VISION_REAL_TIME_TESTS)
  set_tests_properties(${ONDOS_VISION_REAL_TIME_TESTS} PROPERTIES RUN_SERIAL TRUE)
endif()
# The clips play in real time: the real event loop and clock.
target_link_libraries(vision_run_test PRIVATE ondos_vision_requirement_tests ondos::shared_runtime)

# vision_make_sheet: the printed sheet of C-T1 as an A4 PNG, from sheet.json (#307). A dev tool: it links the test
# helpers, so nothing of the Vision program links it.
add_executable(vision_make_sheet tools/make_sheet.cpp)
target_link_libraries(vision_make_sheet PRIVATE ondos::vision_test_helpers)
target_compile_definitions(vision_make_sheet PRIVATE
  ONDOS_C_T1_SHEET_FILE="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T1/sheet.json"
  ONDOS_C_T1_SHEET_PNG="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T1/sheet_a4.png")
ondos_target_settings(vision_make_sheet)

# On the fakes: their virtual clock plays the clips without waiting.
ondos_add_gtest(ondos_vision_requirement_test_tests
  run_test/c_t1_test.cpp
  run_test/c_t1_comparison_test.cpp
  run_test/c_t2_comparison_test.cpp
  run_test/c_t3_comparison_test.cpp
  run_test/c_t4_c_t6_comparison_test.cpp
  run_test/c_t5_c_t8_comparison_test.cpp
  run_test/c_t9_test.cpp)
target_link_libraries(ondos_vision_requirement_test_tests PRIVATE ondos_vision_requirement_tests ondos::shared_fakes)
target_compile_definitions(ondos_vision_requirement_test_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_MODULE_DIR="${PROJECT_SOURCE_DIR}/vision")

ondos_add_gtest(ondos_vision_test_helper_tests
  tests/c_t6_simulation_test.cpp
  tests/c_t6_simulation_comparison_test.cpp
  tests/input_fields_test.cpp
  tests/input_fields_comparison_test.cpp
  tests/python_random_test.cpp
  tests/c_t1_generators_test.cpp
  tests/c_t1_generators_comparison_test.cpp
  tests/test_frames_test.cpp
  tests/test_frames_comparison_test.cpp)
target_link_libraries(ondos_vision_test_helper_tests PRIVATE ondos::vision_test_helpers opencv_imgcodecs)
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_C_T6_MAZE_FILE="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T6/maze.json")
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_DEMO_MAZE_FILE="${PROJECT_SOURCE_DIR}/shared/mazes/demo.json"
  ONDOS_C_T1_SHEET_FILE="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T1/sheet.json"
  ONDOS_C_T1_SHEET_PNG="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T1/sheet_a4.png"
  ONDOS_C_T1_PARAMS_FILE="${PROJECT_SOURCE_DIR}/vision/fixtures/C-T1/params.json")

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
  tests/board_calibrator_comparison_test.cpp
  tests/path_planner_test.cpp
  tests/path_planner_comparison_test.cpp
  tests/event_detector_test.cpp
  tests/event_detector_comparison_test.cpp
  tests/hsv_range_test.cpp
  tests/ball_tracker_test.cpp
  tests/ball_tracker_comparison_test.cpp
  tests/edit_detector_test.cpp
  tests/edit_detector_comparison_test.cpp
  tests/edit_monitor_test.cpp
  tests/edit_monitor_comparison_test.cpp
  tests/edit_state_flow_test.cpp
  tests/maze_reader_test.cpp
  tests/maze_reader_comparison_test.cpp
  tests/maze_scan_path_test.cpp
  tests/frame_stats_test.cpp
  tests/cpu_meter_test.cpp
  tests/overlay_renderer_test.cpp
  tests/overlay_renderer_comparison_test.cpp
  tests/command_line_test.cpp
  tests/camera_search_test.cpp)
target_include_directories(ondos_vision_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_tests PRIVATE ondos::vision_test_helpers opencv_imgproc opencv_imgcodecs)
target_compile_definitions(ondos_vision_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_VISION_CONFIG="${PROJECT_SOURCE_DIR}/vision/config/vision_config.json"
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json"
  ONDOS_EXAMPLE_MAZE_FILE="${PROJECT_SOURCE_DIR}/shared/interfaces/examples/maze_file.json")

# The clip files and clip playback (#299) on the fakes' EventLoop: its virtual clock plays a clip without waiting and
# gives the same times on every run.
ondos_add_gtest(ondos_vision_clip_tests
  tests/clip_files_test.cpp
  tests/clip_comparison_test.cpp)
target_link_libraries(ondos_vision_clip_tests PRIVATE ondos::vision_test_helpers ondos::shared_fakes opencv_imgcodecs)
target_compile_definitions(ondos_vision_clip_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")

# VisionNode (#300) with the real parts on the fakes' EventLoop and broker: synthetic frames at chosen virtual times, and
# what it publishes read back from the fake broker.
ondos_add_gtest(ondos_vision_node_tests
  tests/vision_node_test.cpp
  tests/vision_node_comparison_test.cpp)
target_include_directories(ondos_vision_node_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_node_tests PRIVATE ondos::vision_test_helpers ondos::shared_fakes opencv_imgcodecs)
target_compile_definitions(ondos_vision_node_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_SYNTHETIC_PLATE_CONFIG="${PROJECT_SOURCE_DIR}/vision/tests/synthetic_plate_config.json")

# FrameGrabber's camera thread (#299) needs the real EventLoop and clock: threads do not work with the fakes' virtual
# clock (shared/cpp fakes.h).
ondos_add_gtest(ondos_vision_camera_tests
  tests/frame_grabber_camera_test.cpp)
target_link_libraries(ondos_vision_camera_tests PRIVATE ondos::vision ondos::shared_runtime)
