add_library(dc_domain STATIC
    cycle_calculator.cpp
    card_batch_validator.cpp
    curator_pipeline.cpp
    daily_card_service.cpp
)

target_include_directories(dc_domain
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

# Architectural guardrail: dc_domain links ONLY dc_contracts (zero third-party or OS libraries!)
target_link_libraries(dc_domain
    PUBLIC  dc_contracts
)

target_compile_options(dc_domain PRIVATE -Wall -Wextra -Wpedantic)
