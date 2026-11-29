# All third-party dependencies are fetched once into build/_deps.
# UPDATE_DISCONNECTED avoids a network round-trip on every re-configure.
#
# Third-party code is kept warning-free in our build:
#  - SYSTEM (CMake 3.25) marks their include dirs as system headers, so their
#    headers don't warn inside our translation units (e.g. gtest-printers.h
#    -Wcharacter-conversion on clang 22);
#  - hc_silence_targets() compiles their own sources with warnings off (e.g.
#    the deprecated <codecvt> in whisper.cpp's parakeet.cpp);
#  - CMAKE_WARN_DEPRECATED is off while their CMakeLists run (whisper's old
#    cmake_minimum_required).
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

function(hc_silence_targets dir)
    get_property(targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS targets)
        get_target_property(type ${t} TYPE)
        if(type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY|EXECUTABLE)$")
            if(MSVC)
                target_compile_options(${t} PRIVATE /w)
            else()
                target_compile_options(${t} PRIVATE -w)
            endif()
            if(WIN32)
                target_compile_definitions(${t} PRIVATE _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS _CRT_SECURE_NO_WARNINGS)
            endif()
        endif()
    endforeach()
    get_property(subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(sub IN LISTS subdirs)
        hc_silence_targets(${sub})
    endforeach()
endfunction()

set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)

find_package(Threads REQUIRED)

# --- nlohmann_json ----------------------------------------------------------
# OVERRIDE_FIND_PACKAGE makes ModelStore's own find_package(nlohmann_json)
# resolve to this copy.
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        UPDATE_DISCONNECTED TRUE
        SYSTEM
        OVERRIDE_FIND_PACKAGE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# --- CppLocalLlmCodeAssist: model storage (CppLmmModelStore) + spdlog -------
# We only *populate* the repo (SOURCE_SUBDIR points at a directory with no
# CMakeLists.txt, so cppcoder itself is not built) and then add the two
# pieces we reuse: its vendored spdlog and its ModelStore library. Point
# FETCHCONTENT_SOURCE_DIR_CPPLOCALLLMCODEASSIST at a local checkout to
# develop against your working copy instead.
set(HC_CPPLLM_TAG 6ac9989389cf977b52a9fd0c3a084776ee7fcd55 CACHE STRING
    "CppLocalLlmCodeAssist commit providing CppLmmModelStore")
FetchContent_Declare(CppLocalLlmCodeAssist
    GIT_REPOSITORY https://github.com/cschladetsch/CppLocalLlmCodeAssist.git
    GIT_TAG ${HC_CPPLLM_TAG}
    UPDATE_DISCONNECTED TRUE
    SOURCE_SUBDIR _populate_only)
FetchContent_MakeAvailable(CppLocalLlmCodeAssist)
set(HC_CPPLLM_DIR ${cpplocalllmcodeassist_SOURCE_DIR})

set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${HC_CPPLLM_DIR}/external/spdlog ${CMAKE_BINARY_DIR}/_deps/spdlog-build SYSTEM)
hc_silence_targets(${HC_CPPLLM_DIR}/external/spdlog)

if(HC_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    add_subdirectory(${HC_CPPLLM_DIR}/external/googletest ${CMAKE_BINARY_DIR}/_deps/googletest-build SYSTEM)
    hc_silence_targets(${HC_CPPLLM_DIR}/external/googletest)
endif()

set(MODELSTORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MODELSTORE_ALLOW_FETCHCONTENT OFF CACHE BOOL "" FORCE)
add_subdirectory(${HC_CPPLLM_DIR}/external/CppLmmModelStore ${CMAKE_BINARY_DIR}/_deps/modelstore-build SYSTEM)
hc_silence_targets(${HC_CPPLLM_DIR}/external/CppLmmModelStore)

# --- whisper.cpp (speech-to-text, also used for wake-word spotting) ---------
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(WHISPER_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(GGML_CCACHE OFF CACHE BOOL "" FORCE)
# ggml has its own thread pool; OpenMP isn't needed (and clang on Windows
# doesn't find it, which only produces a warning).
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
FetchContent_Declare(whisper
    GIT_REPOSITORY https://github.com/ggml-org/whisper.cpp.git
    GIT_TAG v1.9.6
    GIT_SHALLOW TRUE
    UPDATE_DISCONNECTED TRUE
    SYSTEM)
FetchContent_MakeAvailable(whisper)
hc_silence_targets(${whisper_SOURCE_DIR})

# --- miniaudio (capture + playback, single file, no system deps) ------------
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE
    UPDATE_DISCONNECTED TRUE
    SOURCE_SUBDIR _populate_only)
FetchContent_MakeAvailable(miniaudio)
add_library(hc_miniaudio STATIC ${miniaudio_SOURCE_DIR}/miniaudio.c)
target_compile_options(hc_miniaudio PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>)
target_include_directories(hc_miniaudio SYSTEM PUBLIC ${miniaudio_SOURCE_DIR})
target_link_libraries(hc_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
    target_link_libraries(hc_miniaudio PUBLIC m)
endif()

# --- cpp-httplib (the web page's local HTTP server; header only) -------------
# The same version CppLocalLlmCodeAssist's chat server uses. Plain HTTP on
# 127.0.0.1 only, so no OpenSSL.
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.1
    GIT_SHALLOW TRUE
    UPDATE_DISCONNECTED TRUE
    SOURCE_SUBDIR _populate_only)
FetchContent_MakeAvailable(httplib)
add_library(hc_httplib INTERFACE)
target_include_directories(hc_httplib SYSTEM INTERFACE ${httplib_SOURCE_DIR})
target_link_libraries(hc_httplib INTERFACE Threads::Threads)
if(WIN32)
    target_link_libraries(hc_httplib INTERFACE ws2_32 crypt32)
endif()

# --- HTTPS -------------------------------------------------------------------
# Windows uses WinHTTP (ships with the OS, uses the system cert store and
# proxy settings), everywhere else libcurl.
if(NOT WIN32)
    find_package(CURL REQUIRED)
endif()
