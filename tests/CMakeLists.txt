# GoogleTest comes from CppLocalLlmCodeAssist's vendored copy (see
# cmake/Dependencies.cmake), so the whole family of repos shares one version.
include(GoogleTest)

add_executable(hc_tests
    ActionsTests.cpp
    AudioTests.cpp
    AnthropicTests.cpp
    ConfigTests.cpp
    CustomActionsTests.cpp
    HttpTests.cpp
    ModelsTests.cpp
    OllamaTests.cpp
    ProcessTests.cpp
    SegmenterTests.cpp
    SkillsTests.cpp
    SttTests.cpp
    TtsTests.cpp
    WakeWordTests.cpp
    WeatherTests.cpp
)
target_link_libraries(hc_tests PRIVATE hc_core GTest::gtest_main)
gtest_discover_tests(hc_tests DISCOVERY_TIMEOUT 60)
