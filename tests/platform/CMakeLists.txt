if(WIN32)
    add_executable(dc_platform_win32_tests windows_platform_test.cpp)
    target_link_libraries(dc_platform_win32_tests PRIVATE
        dc_platform_win32 dc_persistence dc_infra GTest::gtest_main)
    target_compile_definitions(dc_platform_win32_tests PRIVATE
        TEST_WORKSPACE=L"${CMAKE_CURRENT_BINARY_DIR}/fixture")
    add_test(NAME dc_platform_win32_tests COMMAND dc_platform_win32_tests)
    set_tests_properties(dc_platform_win32_tests PROPERTIES ENVIRONMENT "${DAILYCARD_TEST_ENV}")
    return()
endif()

add_executable(dc_platform_linux_tests
    linux_platform_test.cpp
)

pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0)

target_link_libraries(dc_platform_linux_tests
    PRIVATE dc_platform_linux
            PkgConfig::GLIB2
            GTest::gtest
            GTest::gtest_main
            Threads::Threads
)

add_test(NAME dc_platform_linux_tests COMMAND dc_platform_linux_tests)
