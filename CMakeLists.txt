cmake_minimum_required(VERSION 3.25)
project(CppComputerVoice VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    # whisper inference is painfully slow in Debug; default to an optimised build.
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# This app is built in place and never installed. Dependencies (ModelStore,
# whisper.cpp) declare install()/install(EXPORT) rules that CMake validates at
# generate time and that fail against in-tree FetchContent targets. Turning
# install() into a no-op avoids both that and the "CMAKE_SKIP_INSTALL_RULES
# was enabled even though installation rules have been specified" warning.
function(install)
endfunction()

# Every executable (app, tests) and DLL lands in <repo>/bin, for all
# presets and configurations. Static libraries stay in the build tree.
set(HC_BIN_DIR ${CMAKE_SOURCE_DIR}/bin)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${HC_BIN_DIR})
foreach(config IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config} ${HC_BIN_DIR})
endforeach()

option(HC_BUILD_TESTS "Build unit tests" ON)
set(HC_SANITIZE "" CACHE STRING "Clang/GCC sanitizers for our own code, e.g. address,undefined")

include(cmake/Dependencies.cmake)

add_subdirectory(src)
add_subdirectory(plugins)

if(HC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
