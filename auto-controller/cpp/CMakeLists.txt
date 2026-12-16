# auto-controller/cpp: C++ runtime and training-data port (docs/porting/PORTING.md, section 13).

add_library(ondos_auto_controller STATIC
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

ondos_add_gtest(ondos_auto_controller_tests
  tests/recording_reader_test.cpp
  tests/recording_reader_comparison_test.cpp
  tests/d_t6_test.cpp)
target_link_libraries(ondos_auto_controller_tests PRIVATE ondos::auto_controller ondos::shared_fakes)
target_compile_definitions(ondos_auto_controller_tests PRIVATE
  ONDOS_REPO_DIR="${PROJECT_SOURCE_DIR}"
  ONDOS_AUTO_CONTROLLER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
  ONDOS_RECORDING_READER_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
