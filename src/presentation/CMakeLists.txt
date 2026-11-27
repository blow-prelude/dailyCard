add_library(dc_presentation STATIC
    view_model_serializer.cpp
    json_ipc_router.cpp
    shell_coordinator.cpp
)

target_include_directories(dc_presentation
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

target_link_libraries(dc_presentation
    PUBLIC  dc_contracts
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_options(dc_presentation PRIVATE -Wall -Wextra -Wpedantic)
