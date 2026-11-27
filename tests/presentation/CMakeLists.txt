add_executable(dc_presentation_tests
    presentation_test.cpp
)

target_link_libraries(dc_presentation_tests
    PRIVATE dc_presentation
            nlohmann_json::nlohmann_json
            GTest::gtest
            GTest::gmock
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_presentation_tests COMMAND dc_presentation_tests)
