# Settings for every target built from our own code.
# Warnings are errors in our code only; vcpkg headers are included as external/system headers.

function(ondos_target_settings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /external:anglebrackets /external:W0)
    return()
  endif()

  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
  # gcc 12 (Debian 12) gives false -Wmaybe-uninitialized warnings for std::optional in Release (gcc bug 80635).
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
    target_compile_options(${target} PRIVATE -Wno-error=maybe-uninitialized)
  endif()
  if(ONDOS_SANITIZE)
    set(sanitizer_flags -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_compile_options(${target} PRIVATE ${sanitizer_flags})
    target_link_options(${target} PRIVATE ${sanitizer_flags})
  endif()
endfunction()

# A GoogleTest executable registered with ctest.
function(ondos_add_gtest target)
  add_executable(${target} ${ARGN})
  target_link_libraries(${target} PRIVATE GTest::gtest_main)
  ondos_target_settings(${target})
  include(GoogleTest)
  gtest_discover_tests(${target} DISCOVERY_MODE PRE_TEST)
endfunction()

# A program the launcher starts (IF-03): built into build/<preset>/bin/<config>, the launcher's cpp_folder. Only for
# these programs: every module's test program is called run_test, and in one folder they would overwrite each other.
function(ondos_station_program target)
  set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
endfunction()
