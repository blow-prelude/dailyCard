add_executable(dailycard_app
    main.cpp
)

target_link_libraries(dailycard_app
    PRIVATE dc_presentation
            dc_domain
            dc_persistence
            dc_gateway
            dc_infra
            dc_platform_linux
            Threads::Threads
)

target_compile_options(dailycard_app PRIVATE -Wall -Wextra -Wpedantic)
