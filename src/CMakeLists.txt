# Public headers live in <repo>/include; listing them keeps them visible in IDEs.
set(HC_INCLUDE_DIR ${PROJECT_SOURCE_DIR}/include)
file(GLOB_RECURSE HC_HEADERS CONFIGURE_DEPENDS ${HC_INCLUDE_DIR}/*.hpp ${HC_INCLUDE_DIR}/*.h)

function(hc_warnings target)
    if(MSVC)  # cl.exe and clang-cl
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()   # gcc, clang++ (including clang++ targeting the MSVC ABI on Windows)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion)
    endif()
    if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
        # clang++'s GNU-style driver doesn't add /utf-8 for us; keep literals UTF-8.
        target_compile_options(${target} PRIVATE -finput-charset=UTF-8)
    endif()
    if(HC_SANITIZE)
        # e.g. -DHC_SANITIZE=address,undefined (CI's sanitizer job). Only our
        # own code is instrumented; the link flag reaches every executable
        # through hc_core.
        target_compile_options(${target} PRIVATE -fsanitize=${HC_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    endif()
endfunction()

add_library(hc_core STATIC
    Acknowledger.cpp
    Actions.cpp
    Assistant.cpp
    Audio.cpp
    BargeIn.cpp
    Anthropic.cpp
    Config.cpp
    Desktop.cpp
    EchoCancel.cpp
    Http.cpp
    ImageGen.cpp
    Memory.cpp
    ModelPicker.cpp
    Models.cpp
    Paths.cpp
    Ollama.cpp
    Plugins.cpp
    Process.cpp
    Refiner.cpp
    Segmenter.cpp
    SpokenText.cpp
    OAuth.cpp
    Skill.cpp
    SkillRouter.cpp
    StateFile.cpp
    StreamText.cpp
    Tray.cpp
    Stt.cpp
    Training.cpp
    Tts.cpp
    Utterance.cpp
    UtteranceLog.cpp
    Volume.cpp
    WakeWord.cpp
    WebServer.cpp
    ${HC_HEADERS}
)
if(WIN32)
    target_sources(hc_core PRIVATE HttpWinHttp.cpp DesktopWin.cpp)
    # msdmo/dmoguids/wmcodecdspuuid/strmiids/uuid: the Voice Capture DSP (echo cancellation)
    target_link_libraries(hc_core PUBLIC winhttp shell32 ole32 msdmo dmoguids wmcodecdspuuid strmiids uuid powrprof
        gdiplus iphlpapi ws2_32 dxva2 advapi32)  # DesktopWin.cpp: screenshots, local addresses, monitor brightness, registry
    target_compile_definitions(hc_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_sources(hc_core PRIVATE HttpCurl.cpp)
    target_link_libraries(hc_core PUBLIC CURL::libcurl ${CMAKE_DL_LIBS})
endif()

target_include_directories(hc_core PUBLIC ${HC_INCLUDE_DIR})
target_link_libraries(hc_core PUBLIC
    ModelStore::ModelStore
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    whisper
    hc_miniaudio
    Threads::Threads)
# httplib stays private: only WebServer.cpp includes it (it pulls in <windows.h>/winsock).
target_link_libraries(hc_core PRIVATE hc_httplib)
target_compile_features(hc_core PUBLIC cxx_std_23)
hc_warnings(hc_core)
if(HC_SANITIZE)
    target_link_options(hc_core PUBLIC -fsanitize=${HC_SANITIZE})
endif()
if(WIN32)
    # The CRT's "use _s variants" deprecations are noise for portable code.
    target_compile_definitions(hc_core PUBLIC _CRT_SECURE_NO_WARNINGS)
endif()

# Built-in skills, one file each. They register themselves at static-init
# time (HC_REGISTER_SKILL), so they are an OBJECT library: linking its
# objects straight into each executable keeps the linker from discarding
# registrations that nothing references, which a static archive would do.
file(GLOB HC_SKILL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/skills/*.cpp)
add_library(hc_skills OBJECT ${HC_SKILL_SOURCES})
target_link_libraries(hc_skills PUBLIC hc_core)
hc_warnings(hc_skills)

add_executable(hey-computer main.cpp)
target_link_libraries(hey-computer PRIVATE hc_core hc_skills)
hc_warnings(hey-computer)
