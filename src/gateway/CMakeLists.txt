add_library(dc_gateway STATIC
    composite_web_search_engine.cpp
    lexbor_content_extractor.cpp
    anthropic_llm_client.cpp
)

target_include_directories(dc_gateway
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

target_link_libraries(dc_gateway
    PUBLIC  dc_contracts
    PRIVATE lexbor_static
            nlohmann_json::nlohmann_json
)

target_compile_options(dc_gateway PRIVATE -Wall -Wextra -Wpedantic)
