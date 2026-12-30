# control-station/cpp: the C++ part of E · Control Station (docs/porting/PORTING.md, section 13).
# ondos_control_station_fixtures: the stand-ins for other modules that the E tests use (PretendPlatform,
# PretendGameManager, PretendModule, GameWorld).
# It links ondos::shared only. The program that uses it links ondos::shared_runtime, and the tests link
# ondos::shared_fakes, never both: they define the same functions.

add_library(ondos_control_station_fixtures STATIC
  fixtures/game_world.cpp
  fixtures/pretend_game_manager.cpp
  fixtures/pretend_module.cpp
  fixtures/pretend_platform.cpp
  fixtures/timer_period.cpp)
add_library(ondos::control_station_fixtures ALIAS ondos_control_station_fixtures)
target_include_directories(ondos_control_station_fixtures PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_control_station_fixtures PUBLIC ondos::shared)
ondos_target_settings(ondos_control_station_fixtures)

ondos_add_gtest(ondos_control_station_tests
  tests/game_world_test.cpp
  tests/game_world_comparison_test.cpp
  tests/pretend_game_manager_test.cpp
  tests/pretend_module_test.cpp
  tests/pretend_platform_test.cpp
  tests/pretend_platform_comparison_test.cpp)
target_link_libraries(ondos_control_station_tests PRIVATE
  ondos::control_station_fixtures ondos::shared_fakes)
target_compile_definitions(ondos_control_station_tests PRIVATE
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  ONDOS_INTERFACES_DIR="${PROJECT_SOURCE_DIR}/shared/interfaces")

# ondos_program_support: what the background programs of E share in main() (broker address, stop on a signal). It
# links ondos::shared only; the program links ondos::shared_runtime, the tests ondos::shared_fakes.

add_library(ondos_program_support STATIC program_support/program_support.cpp)
add_library(ondos::program_support ALIAS ondos_program_support)
target_include_directories(ondos_program_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_program_support PUBLIC ondos::shared)
ondos_target_settings(ondos_program_support)

# ondos_recorder: the Recorder class and its parts (#325). It links ondos::shared only. The recorder program links
# ondos::shared_runtime; the tests need no bus, only the fake EventLoop that program_support names.

add_library(ondos_recorder STATIC
  recorder/git_commit.cpp
  recorder/recorder.cpp
  recorder/retained_cache.cpp)
add_library(ondos::recorder ALIAS ondos_recorder)
target_include_directories(ondos_recorder PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_recorder PUBLIC ondos::shared)
ondos_target_settings(ondos_recorder)

add_executable(recorder recorder/main.cpp)
target_link_libraries(recorder PRIVATE ondos::recorder ondos::program_support ondos::shared_runtime)
ondos_target_settings(recorder)
ondos_station_program(recorder)

ondos_add_gtest(ondos_recorder_tests
  tests/recorder_test.cpp
  tests/recorder_comparison_test.cpp
  tests/recorder_helpers_test.cpp
  tests/recorded_patterns_test.cpp)
target_link_libraries(ondos_recorder_tests PRIVATE ondos::recorder ondos::program_support ondos::shared_fakes)
target_compile_definitions(ondos_recorder_tests PRIVATE
  ONDOS_INTERFACES_DIR="${PROJECT_SOURCE_DIR}/shared/interfaces"
  ONDOS_E_T7_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/E-T7"
  ONDOS_IF09_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/shared/cpp/tests/golden/if09")

# ondos_game_manager: the GameManager class and its rules (#323). It links ondos::shared and ondos::program_support
# (the broker address) only. The game_manager program links ondos::shared_runtime; the tests link ondos::shared_fakes
# for the EventLoop of VariablesSaver, while GameManager itself gets its clock and its publish function from the caller.
# The variables file stays out of git (config/ is in .gitignore), like the bridge's.
set(ONDOS_GAME_MANAGER_DEFAULT_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/config/game_manager_config.json")

add_library(ondos_game_manager STATIC
  game_manager/game_id.cpp
  game_manager/game_manager.cpp
  game_manager/game_manager_options.cpp
  game_manager/game_variables.cpp
  game_manager/variables_file.cpp
  game_manager/variables_saver.cpp
  game_manager/warning_rules.cpp)
add_library(ondos::game_manager ALIAS ondos_game_manager)
target_include_directories(ondos_game_manager PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_game_manager PUBLIC ondos::shared ondos::program_support)
target_compile_definitions(ondos_game_manager PRIVATE
  ONDOS_GAME_MANAGER_DEFAULT_CONFIG="${ONDOS_GAME_MANAGER_DEFAULT_CONFIG}")
ondos_target_settings(ondos_game_manager)

add_executable(game_manager game_manager/main.cpp)
target_link_libraries(game_manager PRIVATE ondos::game_manager ondos::shared_runtime)
ondos_target_settings(game_manager)
ondos_station_program(game_manager)

ondos_add_gtest(ondos_game_manager_tests
  tests/game_id_test.cpp
  tests/game_manager_options_test.cpp
  tests/game_variables_test.cpp
  tests/variables_file_test.cpp
  tests/variables_saver_test.cpp
  tests/game_manager_test.cpp
  tests/game_manager_comparison_test.cpp)
target_compile_definitions(ondos_game_manager_tests PRIVATE
  ONDOS_GAME_MANAGER_DEFAULT_CONFIG="${ONDOS_GAME_MANAGER_DEFAULT_CONFIG}")
target_link_libraries(ondos_game_manager_tests PRIVATE ondos::game_manager ondos::shared_fakes)
target_compile_definitions(ondos_game_manager_tests PRIVATE
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")

# ondos_cs_app: the Control Station app's page and panels (#327). It links ondos::shared, Dear ImGui, ImPlot and
# OpenCV's image decoding only. The cs_app program adds the window (GLFW, OpenGL 3.3), the camera texture and
# ondos::shared_runtime; the tests use ondos::shared_fakes and never open a window. cs_app is a console program on
# Windows too (no WIN32), so the launcher's CTRL_BREAK reaches it.

find_package(imgui CONFIG REQUIRED)
find_package(implot CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(OpenGL REQUIRED)

add_library(ondos_cs_app STATIC
  app/app.cpp
  app/camera_panel.cpp
  app/closable_panel.cpp
  app/close_question.cpp
  app/command_sender.cpp
  app/draw_log.cpp
  app/game_panel.cpp
  app/maze_scene.cpp
  app/maze_view.cpp
  app/plot.cpp
  app/plots_panel.cpp
  app/recording_states.cpp
  app/replay_controller.cpp
  app/reply_tracker.cpp
  app/status_panel.cpp
  app/test_log.cpp
  app/theme.cpp
  app/top_bar.cpp
  app/topic_health_monitor.cpp
  app/twin_panel.cpp
  app/twin_scene.cpp
  app/ui_log.cpp
  app/variable_row.cpp
  app/variables_panel.cpp
  app/widgets.cpp)
add_library(ondos::cs_app ALIAS ondos_cs_app)
target_include_directories(ondos_cs_app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# OpenCV decodes the camera's JPEGs (#332); it is in vcpkg.json for Vision already. ondos::replay (below) has the rules
# of what the replay tool plays.
target_link_libraries(ondos_cs_app PUBLIC ondos::shared imgui::imgui implot::implot
  PRIVATE ondos::replay opencv_core opencv_imgcodecs opencv_imgproc)
ondos_target_settings(ondos_cs_app)

add_executable(cs_app app/main.cpp app/app_window.cpp app/fine_timer.cpp app/gl_camera_texture.cpp)
target_link_libraries(cs_app PRIVATE
  ondos::cs_app ondos::program_support ondos::shared_runtime glfw OpenGL::GL
  $<$<PLATFORM_ID:Windows>:winmm>)
# The fonts of the design (#327), read from the repository at start: IBM Plex Sans and IBM Plex Mono, SIL OFL 1.1.
target_compile_definitions(cs_app PRIVATE ONDOS_CS_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/app/fonts")
ondos_target_settings(cs_app)
ondos_station_program(cs_app)

ondos_add_gtest(ondos_cs_app_tests
  tests/app_frame_test.cpp
  tests/camera_panel_test.cpp
  tests/closable_panel_test.cpp
  tests/game_panel_test.cpp
  tests/maze_scene_test.cpp
  tests/maze_view_comparison_test.cpp
  tests/maze_view_test.cpp
  tests/plot_test.cpp
  tests/plots_panel_comparison_test.cpp
  tests/plots_panel_test.cpp
  tests/recording_states_test.cpp
  tests/redraw_timer_test.cpp
  tests/replay_controller_comparison_test.cpp
  tests/replay_controller_test.cpp
  tests/reply_tracker_test.cpp
  tests/status_panel_test.cpp
  tests/test_log_test.cpp
  tests/top_bar_test.cpp
  tests/topic_health_app_test.cpp
  tests/topic_health_comparison_test.cpp
  tests/topic_health_monitor_test.cpp
  tests/twin_panel_comparison_test.cpp
  tests/twin_panel_test.cpp
  tests/variable_row_test.cpp
  tests/variables_panel_comparison_test.cpp
  tests/variables_panel_frame_test.cpp
  tests/variables_panel_test.cpp)
target_link_libraries(ondos_cs_app_tests PRIVATE ondos::cs_app ondos::shared_fakes opencv_core opencv_imgcodecs)
target_compile_definitions(ondos_cs_app_tests PRIVATE
  ONDOS_CS_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/app/fonts"
  ONDOS_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")

# ondos_replay: the replay and listen modes of the playback tool (#326). It links ondos::shared only. The replay
# program links ondos::shared_runtime, the tests ondos::shared_fakes. The fixture mode is ondos::fixture_player.

add_library(ondos_replay STATIC
  replay/replay_commands.cpp
  replay/replay_options.cpp
  replay/replay_rules.cpp
  replay/replayer.cpp)
add_library(ondos::replay ALIAS ondos_replay)
target_include_directories(ondos_replay PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_replay PUBLIC ondos::program_support ondos::shared)
ondos_target_settings(ondos_replay)

add_executable(replay replay/main.cpp)
target_link_libraries(replay PRIVATE ondos::replay ondos::fixture_player ondos::shared_runtime)
ondos_target_settings(replay)
ondos_station_program(replay)

ondos_add_gtest(ondos_replay_tests
  tests/replay_commands_test.cpp
  tests/replay_comparison_test.cpp
  tests/replay_options_test.cpp
  tests/replay_rules_test.cpp
  tests/replay_safety_test.cpp
  tests/replayer_test.cpp)
target_link_libraries(ondos_replay_tests PRIVATE
  ondos::replay ondos::recorder ondos::game_manager ondos::fixture_player ondos::shared_fakes)
target_compile_definitions(ondos_replay_tests PRIVATE
  ONDOS_REPLAY_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/replay"
  ONDOS_E_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")

# The parts of the E requirement tests (run_test/, #334) that need no broker and no window. They link ondos::shared
# only, so their unit tests can use ondos::shared_fakes.

add_library(ondos_control_station_requirement_tests STATIC
  run_test/button_table.cpp
  run_test/command_timing.cpp
  run_test/e_t2_timeline.cpp
  run_test/e_t3_presses.cpp
  run_test/e_t4_cases.cpp
  run_test/e_t5_variables.cpp
  run_test/fixture_lines.cpp
  run_test/request_ids.cpp
  run_test/ui_log_reader.cpp)
target_include_directories(ondos_control_station_requirement_tests PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ondos_control_station_requirement_tests PUBLIC
  ondos::control_station_fixtures ondos::testing)
ondos_target_settings(ondos_control_station_requirement_tests)

# run_test <TEST-ID>; the inputs are in control-station/fixtures/<TEST-ID>/. E-T2 to E-T5 are not in TESTS:
# they open the app's window, which the CI machines do not have, and E-T3 to E-T5 need a person.
ondos_add_run_test(control_station_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/control-station"
  SOURCES
    run_test.cpp
    run_test/app_session.cpp
    run_test/e_t2.cpp
    run_test/e_t3.cpp
    run_test/e_t4.cpp
    run_test/e_t5.cpp
    run_test/press_prompt.cpp
    run_test/stand_in_loop.cpp
  BUS)
target_link_libraries(control_station_run_test PRIVATE
  ondos_control_station_requirement_tests ondos_launcher_parts ondos::program_support ondos::shared_runtime)
add_dependencies(control_station_run_test cs_app game_manager)
if(NOT ONDOS_MOSQUITTO_EXECUTABLE)  # found in shared/cpp; without it the tests need a broker that already runs
  set(ONDOS_MOSQUITTO_EXECUTABLE "")
endif()
target_compile_definitions(control_station_run_test PRIVATE
  ONDOS_CS_APP_EXECUTABLE="$<TARGET_FILE:cs_app>"
  ONDOS_GAME_MANAGER_EXECUTABLE="$<TARGET_FILE:game_manager>"
  ONDOS_MOSQUITTO_CONFIG="${PROJECT_SOURCE_DIR}/shared/bus/mosquitto.conf"
  ONDOS_MOSQUITTO_EXECUTABLE="${ONDOS_MOSQUITTO_EXECUTABLE}")

ondos_add_gtest(ondos_control_station_run_test_tests
  tests/run_test_e_stop_test.cpp
  tests/run_test_parts_test.cpp
  tests/run_test_presses_test.cpp
  tests/run_test_variables_test.cpp)
target_link_libraries(ondos_control_station_run_test_tests PRIVATE
  ondos_control_station_requirement_tests ondos::shared_fakes)
target_compile_definitions(ondos_control_station_run_test_tests PRIVATE
  ONDOS_E_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
