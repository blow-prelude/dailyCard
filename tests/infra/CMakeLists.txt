add_executable(dc_infra_tests
    infra_test.cpp
)

target_link_libraries(dc_infra_tests
    PRIVATE dc_infra
            GTest::gtest
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_infra_tests COMMAND dc_infra_tests)
