add_library(dc_infra STATIC
    system_clock.cpp
    thread_pool_scheduler.cpp
    spdlog_logger.cpp
    cpr_http_client.cpp
    local_secret_obfuscator.cpp
)

target_include_directories(dc_infra
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

target_link_libraries(dc_infra
    PUBLIC  dc_contracts
    PRIVATE cpr::cpr
            spdlog::spdlog
            Threads::Threads
)

target_compile_options(dc_infra PRIVATE -Wall -Wextra -Wpedantic)
