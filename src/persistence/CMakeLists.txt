add_library(dc_persistence STATIC
    database_manager.cpp
    sqlite_repositories.cpp
    asset_stores.cpp
)

target_include_directories(dc_persistence
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

target_link_libraries(dc_persistence
    PUBLIC  dc_contracts
    PRIVATE SQLiteCpp
            SQLite::SQLite3
            nlohmann_json::nlohmann_json
            Threads::Threads
)

target_compile_options(dc_persistence PRIVATE -Wall -Wextra -Wpedantic)
