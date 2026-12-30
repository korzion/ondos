# auto-controller/cpp: C++ runtime and training-data port (docs/porting/PORTING.md, section 13).

add_library(ondos_auto_controller STATIC
  src/action_scaling.cpp
  src/ai_controller.cpp
  src/auto_controller_app.cpp
  src/observation_builder.cpp
  src/observation_scales.cpp
  src/output_shaper.cpp
  src/pid_controller.cpp
  src/recording_reader.cpp
  src/resting_ball_push.cpp
  src/stuck_ball_rescue.cpp)
add_library(ondos::auto_controller ALIAS ondos_auto_controller)
target_include_directories(ondos_auto_controller PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ondos_auto_controller PUBLIC ondos::shared)
ondos_target_settings(ondos_auto_controller)

# TrainEnv (IF-08, issue #317): only for training and offline evaluation, so Bullet stays out of the runtime library.
# vcpkg builds Bullet with double precision (vcpkg.json), as PyBullet; only plate_world.cpp includes Bullet.
# ONDOS_BUILD_TRAIN_ENV=OFF leaves TrainEnv, the Evaluator, the training and their tests (also D-T1, D-T2 and D-T7) out,
# for a build of the runtime programs only; vcpkg still installs Bullet, as it installs everything in vcpkg.json.
option(ONDOS_BUILD_TRAIN_ENV "Build TrainEnv (with Bullet), the Evaluator, train_models and their tests" ON)
if(ONDOS_BUILD_TRAIN_ENV)
find_package(Bullet CONFIG REQUIRED)
add_library(ondos_train_env STATIC
  src/episode_params.cpp
  src/plate_world.cpp
  src/simulated_vision.cpp
  src/tilt_actuator.cpp
  src/train_env.cpp
  src/train_env_config.cpp
  src/train_random.cpp
  src/wall_segment.cpp)
add_library(ondos::train_env ALIAS ondos_train_env)
target_include_directories(ondos_train_env PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ondos_train_env PUBLIC ondos::shared PRIVATE BulletDynamics BulletCollision LinearMath)
target_compile_definitions(ondos_train_env PRIVATE BT_USE_DOUBLE_PRECISION)
ondos_target_settings(ondos_train_env)

# Evaluator (D.5, issue #320): the AI and the PID Controller in TrainEnv, so it needs both libraries.
add_library(ondos_evaluator STATIC
  src/episode_player.cpp
  src/episode_stepper.cpp
  src/evaluator.cpp
  src/maze_target.cpp)
add_library(ondos::evaluator ALIAS ondos_evaluator)
target_link_libraries(ondos_evaluator PUBLIC ondos::auto_controller ondos::train_env)
ondos_target_settings(ondos_evaluator)

# Learning (D.5): BCTrainer and PPOTrainer with their own small network code, so the training needs no library that the
# runtime programs do not have, except Bullet. The threads play the environments and calculate the gradients.
find_package(Threads REQUIRED)
add_library(ondos_training STATIC
  src/actor_critic.cpp
  src/adam.cpp
  src/bc_trainer.cpp
  src/behaviour_cloning.cpp
  src/mlp.cpp
  src/model_saving.cpp
  src/parallel.cpp
  src/ppo_player.cpp
  src/ppo_trainer.cpp
  src/ppo_updater.cpp
  src/row_batches.cpp
  src/training_config.cpp
  src/training_evaluation.cpp)
add_library(ondos::training ALIAS ondos_training)
target_link_libraries(ondos_training PUBLIC ondos::evaluator PRIVATE Threads::Threads)
ondos_target_settings(ondos_training)

# The training program; it runs offline, never during a game (auto-controller/ai/README.md, Training in C++).
add_executable(train_models train_models.cpp)
target_link_libraries(train_models PRIVATE ondos::training)
target_compile_definitions(train_models PRIVATE
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models"
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")
ondos_target_settings(train_models)
endif()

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
ondos_station_program(auto_controller)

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
  tests/recording_reader_comparison_test.cpp
  tests/resting_ball_push_test.cpp
  tests/stuck_ball_rescue_test.cpp)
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

# TrainEnv unit tests and the comparison test with the Python classes (tests/golden/train_env/README.md).
if(ONDOS_BUILD_TRAIN_ENV)
ondos_add_gtest(ondos_train_env_tests
  tests/train_env_test.cpp
  tests/train_env_comparison_test.cpp)
target_link_libraries(ondos_train_env_tests PRIVATE ondos::train_env)
target_compile_definitions(ondos_train_env_tests PRIVATE
  ONDOS_TRAIN_ENV_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/train_env"
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")

# Evaluator: unit tests, the comparison test with Python (tests/golden/evaluator/README.md) and tests of D-T1, D-T2
# and D-T7.
ondos_add_gtest(ondos_evaluator_tests
  run_test/d_t1_d_t2.cpp
  run_test/d_t7.cpp
  run_test/train_env_inputs.cpp
  tests/d_t1_d_t2_test.cpp
  tests/d_t7_test.cpp
  tests/evaluator_test.cpp
  tests/evaluator_comparison_test.cpp)
target_include_directories(ondos_evaluator_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_evaluator_tests PRIVATE ondos::evaluator ondos::testing)
target_compile_definitions(ondos_evaluator_tests PRIVATE
  ONDOS_EVALUATOR_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/evaluator"
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models"
  ONDOS_MODULE_DIR="${PROJECT_SOURCE_DIR}/auto-controller"
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}")

# Learning: unit tests and the comparison test with Stable-Baselines3 and BCTrainer (tests/golden/training/README.md).
ondos_add_gtest(ondos_training_tests
  tests/training_comparison_test.cpp
  tests/training_test.cpp)
target_link_libraries(ondos_training_tests PRIVATE ondos::training)
target_compile_definitions(ondos_training_tests PRIVATE
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}"
  ONDOS_TRAINING_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/training")
endif()

# run_test <TEST-ID>; the inputs are in auto-controller/fixtures/<TEST-ID>/.
set(ONDOS_AUTO_CONTROLLER_RUN_TEST_SOURCES run_test.cpp run_test/d_t3.cpp run_test/d_t4.cpp)
set(ONDOS_AUTO_CONTROLLER_CTEST_IDS D-T5 D-T6)
if(ONDOS_BUILD_TRAIN_ENV)
  list(APPEND ONDOS_AUTO_CONTROLLER_RUN_TEST_SOURCES
    run_test/d_t1_d_t2.cpp
    run_test/d_t7.cpp
    run_test/train_env_inputs.cpp)
  list(APPEND ONDOS_AUTO_CONTROLLER_CTEST_IDS D-T7)
  if(NOT ONDOS_SANITIZE)
    # Half a minute in a Release build, but several minutes with the sanitizers: ctest leaves them out there, and
    # ondos_evaluator_tests runs their code in every build.
    list(APPEND ONDOS_AUTO_CONTROLLER_CTEST_IDS D-T1 D-T2)
  endif()
endif()
ondos_add_run_test(auto_controller_run_test
  MODULE_DIR "${PROJECT_SOURCE_DIR}/auto-controller"
  SOURCES ${ONDOS_AUTO_CONTROLLER_RUN_TEST_SOURCES}
  BUS
  TESTS ${ONDOS_AUTO_CONTROLLER_CTEST_IDS})
target_include_directories(auto_controller_run_test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(auto_controller_run_test PRIVATE ondos::auto_controller)
if(ONDOS_BUILD_TRAIN_ENV)
  target_link_libraries(auto_controller_run_test PRIVATE ondos::evaluator)
  target_compile_definitions(auto_controller_run_test PRIVATE ONDOS_HAS_EVALUATOR)
endif()
target_compile_definitions(auto_controller_run_test PRIVATE
  ONDOS_MODELS_DIR="${PROJECT_SOURCE_DIR}/auto-controller/ai/models")
