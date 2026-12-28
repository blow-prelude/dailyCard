add_executable(dc_persistence_tests
    persistence_test.cpp
)

target_compile_definitions(dc_persistence_tests
    PRIVATE DAILYCARD_SOURCE_RESOURCE_DIR="${PROJECT_SOURCE_DIR}/resources"
)

target_link_libraries(dc_persistence_tests
    PRIVATE dc_persistence
            dc_infra
            GTest::gtest
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_persistence_tests COMMAND dc_persistence_tests)
if(WIN32)
    set_tests_properties(dc_persistence_tests PROPERTIES ENVIRONMENT "${DAILYCARD_TEST_ENV}")
endif()
