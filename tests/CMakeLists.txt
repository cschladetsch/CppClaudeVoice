# GoogleTest comes from CppLocalLlmCodeAssist's vendored copy (see
# cmake/Dependencies.cmake), so the whole family of repos shares one version.
include(GoogleTest)

add_executable(hc_tests
    ActionsTests.cpp
    AssistantTests.cpp
    AcknowledgerTests.cpp
    AudioTests.cpp
    CalcTests.cpp
    AnthropicTests.cpp
    ConfigTests.cpp
    CustomActionsTests.cpp
    DesktopSkillsTests.cpp
    HttpTests.cpp
    ImageTests.cpp
    MemoryTests.cpp
    ModelsTests.cpp
    ModelPickerTests.cpp
    NewSkillsTests.cpp
    NotesTests.cpp
    WebSkillsTests.cpp
    OllamaTests.cpp
    PathsTests.cpp
    PluginTests.cpp
    ProcessTests.cpp
    RefinerTests.cpp
    SegmenterTests.cpp
    SkillRouterTests.cpp
    SkillsTests.cpp
    TrainingTests.cpp
    SleepTests.cpp
    StreamingTests.cpp
    SttTests.cpp
    TtsTests.cpp
    VolumeTests.cpp
    WakeWordTests.cpp
    WeatherTests.cpp
    WebServerTests.cpp
)
if(HC_SANITIZE)
    target_compile_options(hc_tests PRIVATE -fsanitize=${HC_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
endif()
target_link_libraries(hc_tests PRIVATE hc_core hc_skills hc_httplib GTest::gtest_main)
# The plugin test loads the sample plugin that the build puts in bin/plugins.
add_dependencies(hc_tests dice)
target_compile_definitions(hc_tests PRIVATE HC_TEST_PLUGIN="$<TARGET_FILE:dice>")
gtest_discover_tests(hc_tests DISCOVERY_TIMEOUT 60)

# Real recordings through the real listening loop (tests/audio/README.md).
# Skipped where the whisper models aren't in the shared model folder (CI).
add_executable(hc_audio_tests AudioRegressionTests.cpp)
target_link_libraries(hc_audio_tests PRIVATE hc_core GTest::gtest_main)
target_compile_definitions(hc_audio_tests PRIVATE HC_AUDIO_CASES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/audio")
if(HC_SANITIZE)
    target_compile_options(hc_audio_tests PRIVATE -fsanitize=${HC_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
endif()
gtest_discover_tests(hc_audio_tests DISCOVERY_TIMEOUT 60 PROPERTIES LABELS audio)
