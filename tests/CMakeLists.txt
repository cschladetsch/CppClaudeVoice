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
    ModelsTests.cpp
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
