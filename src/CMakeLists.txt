# Public headers live in <repo>/include; listing them keeps them visible in IDEs.
set(HC_INCLUDE_DIR ${PROJECT_SOURCE_DIR}/include)
file(GLOB HC_HEADERS CONFIGURE_DEPENDS ${HC_INCLUDE_DIR}/*.hpp)

add_library(hc_core STATIC
    Actions.cpp
    Audio.cpp
    Anthropic.cpp
    Config.cpp
    CustomActions.cpp
    Http.cpp
    Models.cpp
    Ollama.cpp
    Process.cpp
    Segmenter.cpp
    Skills.cpp
    Stt.cpp
    Tts.cpp
    Utterance.cpp
    WakeWord.cpp
    Weather.cpp
    Assistant.cpp
    ${HC_HEADERS}
)
if(WIN32)
    target_sources(hc_core PRIVATE HttpWinHttp.cpp)
    target_link_libraries(hc_core PUBLIC winhttp shell32 ole32)
    target_compile_definitions(hc_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_sources(hc_core PRIVATE HttpCurl.cpp)
    target_link_libraries(hc_core PUBLIC CURL::libcurl)
endif()

target_include_directories(hc_core PUBLIC ${HC_INCLUDE_DIR})
target_link_libraries(hc_core PUBLIC
    ModelStore::ModelStore
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    whisper
    hc_miniaudio
    Threads::Threads)
target_compile_features(hc_core PUBLIC cxx_std_23)

if(MSVC)  # cl.exe and clang-cl
    target_compile_options(hc_core PRIVATE /W4 /permissive- /utf-8)
else()   # gcc, clang++ (including clang++ targeting the MSVC ABI on Windows)
    target_compile_options(hc_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion)
endif()
if(WIN32)
    # The CRT's "use _s variants" deprecations are noise for portable code.
    target_compile_definitions(hc_core PUBLIC _CRT_SECURE_NO_WARNINGS)
endif()

add_executable(hey-computer main.cpp)
target_link_libraries(hey-computer PRIVATE hc_core)
if(MSVC)
    target_compile_options(hey-computer PRIVATE /W4 /permissive- /utf-8)
endif()
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # clang++'s GNU-style driver doesn't add /utf-8 for us; keep literals UTF-8.
    target_compile_options(hc_core PRIVATE -finput-charset=UTF-8)
endif()
