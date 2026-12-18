# vision/cpp: the C++ part of C · Vision (docs/porting/PORTING.md, section 13).
#
# ondos_vision_test_helpers: what the C tests share (#298): the input checks of params.json (input_fields), later the
# maze layouts and the synthetic camera frames. Tests only; it links ondos::shared.

add_library(ondos_vision_test_helpers STATIC tests/input_fields.cpp)
add_library(ondos::vision_test_helpers ALIAS ondos_vision_test_helpers)
target_include_directories(ondos_vision_test_helpers PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(ondos_vision_test_helpers PUBLIC ondos::shared)
ondos_target_settings(ondos_vision_test_helpers)

ondos_add_gtest(ondos_vision_test_helper_tests
  tests/input_fields_test.cpp
  tests/input_fields_comparison_test.cpp)
target_link_libraries(ondos_vision_test_helper_tests PRIVATE ondos::vision_test_helpers)
target_compile_definitions(ondos_vision_test_helper_tests PRIVATE
  ONDOS_VISION_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
