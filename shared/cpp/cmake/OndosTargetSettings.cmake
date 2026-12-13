# Settings for every target built from our own code.
# Warnings are errors in our code only; vcpkg headers are included as external/system headers.

function(ondos_target_settings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /external:anglebrackets /external:W0)
    return()
  endif()

  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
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
