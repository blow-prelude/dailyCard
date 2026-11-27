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
