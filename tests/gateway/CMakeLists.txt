add_executable(dc_gateway_tests
    gateway_test.cpp
)

target_link_libraries(dc_gateway_tests
    PRIVATE dc_gateway
            GTest::gtest
            GTest::gmock
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_gateway_tests COMMAND dc_gateway_tests)
