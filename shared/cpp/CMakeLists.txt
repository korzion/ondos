# shared/cpp: the C++ counterpart of shared/ (docs/porting/PORTING.md, section 5).
# Build skeleton (#257); headers (#256) and the generated code (#258) follow.

add_library(ondos_shared INTERFACE)
add_library(ondos::shared ALIAS ondos_shared)
target_include_directories(ondos_shared INTERFACE "${PROJECT_SOURCE_DIR}/shared/firmware/include")

ondos_add_gtest(ondos_shared_tests
  tests/smoke_test.cpp)
target_link_libraries(ondos_shared_tests PRIVATE ondos::shared)
