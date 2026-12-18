# One build for all C++ code of Ondos (docs/porting/PORTING.md, sections 5, 6 and 11).
# Dependencies come from vcpkg in manifest mode (vcpkg.json); see CMakePresets.json.
cmake_minimum_required(VERSION 3.25)

project(ondos VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ONDOS_SANITIZE "Build our code with AddressSanitizer and UndefinedBehaviorSanitizer (gcc only)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/shared/cpp/cmake")
include(OndosTargetSettings)
include(OndosRunTest)

enable_testing()
find_package(GTest CONFIG REQUIRED)
# Vision (PORTING.md section 6): OpenCV 4.14.0 from the vcpkg baseline, only the features in vcpkg.json. Found here so
# that vision/cpp and the check in shared/cpp both see it.
find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs videoio calib3d objdetect)

add_subdirectory(shared/cpp)

# Each module adds its own targets in <module>/cpp/ (CONTRIBUTING, C++ port).
set(ONDOS_MODULE_FOLDERS tilting-platform glove-controller vision auto-controller control-station)
foreach(module_folder IN LISTS ONDOS_MODULE_FOLDERS)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${module_folder}/cpp/CMakeLists.txt")
    add_subdirectory("${module_folder}/cpp")
  endif()
endforeach()
