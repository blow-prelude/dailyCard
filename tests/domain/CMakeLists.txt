add_executable(dc_domain_tests
    domain_test.cpp
)

target_link_libraries(dc_domain_tests
    PRIVATE dc_domain
            GTest::gtest
            GTest::gmock
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_domain_tests COMMAND dc_domain_tests)
