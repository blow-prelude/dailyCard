include(FetchContent)

set(FETCHCONTENT_QUIET OFF)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

find_package(Threads REQUIRED)

if(WIN32)
    # Build the existing CPR and SQLiteCpp dependencies without global packages.
    set(CPR_USE_SYSTEM_CURL OFF CACHE BOOL "" FORCE)
    set(SQLITECPP_INTERNAL_SQLITE ON CACHE BOOL "" FORCE)
    set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
    set(CURL_ZLIB OFF CACHE STRING "" FORCE)
    set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
    set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
    set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
    set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(SPDLOG_WCHAR_FILENAMES ON CACHE BOOL "" FORCE)
    FetchContent_Declare(curl
        URL https://curl.se/download/curl-8.19.0.tar.xz
        URL_HASH SHA256=4EB41489790D19E190D7AC7E18E82857CDD68AF8F4E66B292CED562D333F11DF
    )
else()
    find_package(CURL REQUIRED)
    find_package(SQLite3 REQUIRED)
    set(CPR_USE_SYSTEM_CURL ON CACHE BOOL "" FORCE)
    set(SQLITECPP_INTERNAL_SQLITE OFF CACHE BOOL "" FORCE)
endif()

# 1. spdlog (prefer system package, fallback to locked tag)
find_package(spdlog QUIET)
if(NOT spdlog_FOUND)
    FetchContent_Declare(
        spdlog
        URL https://codeload.github.com/gabime/spdlog/tar.gz/refs/tags/v1.13.0
        URL_HASH SHA256=534F2EE1A4DCBEB22249856EDFB2BE76A1CF4F708A20B0AC2ED090EE24CFDBC9
    )
    FetchContent_MakeAvailable(spdlog)
endif()

# 2. nlohmann/json (prefer system package, fallback to locked tag)
find_package(nlohmann_json 3.10 QUIET)
if(NOT nlohmann_json_FOUND)
    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        nlohmann_json
        URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.11.3
        URL_HASH SHA256=0D8EF5AF7F9794E3263480193C491549B2BA6CC74BB018906202ADA498A79406
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# 3. libcpr/cpr (locked v1.10.5)
set(CPR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CPR_BUILD_TESTS_SSL OFF CACHE BOOL "" FORCE)
set(CPR_ENABLE_SSL ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    cpr
    URL https://codeload.github.com/libcpr/cpr/tar.gz/refs/tags/1.10.5
    URL_HASH SHA256=C8590568996CEA918D7CF7EC6845D954B9B95AB2C4980B365F582A665DEA08D8
)
FetchContent_MakeAvailable(cpr)

# 4. lexbor HTML5 + CSS selector engine (locked v2.3.0, static only)
set(LEXBOR_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_TESTS_CPP OFF CACHE BOOL "" FORCE)
set(LEXBOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LEXBOR_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    lexbor
    URL https://codeload.github.com/lexbor/lexbor/tar.gz/refs/tags/v2.3.0
    URL_HASH SHA256=522AD446CD01D89CB870C6561944674E897F8ADA523F234D5BE1F8D2D7D236B7
)
FetchContent_MakeAvailable(lexbor)

# 5. SRombauts/SQLiteCpp (locked 3.3.1)
set(SQLITECPP_RUN_CPPLINT OFF CACHE BOOL "" FORCE)
set(SQLITECPP_RUN_CPPCHECK OFF CACHE BOOL "" FORCE)
set(SQLITECPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SQLITECPP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    SQLiteCpp
    URL https://codeload.github.com/SRombauts/SQLiteCpp/tar.gz/refs/tags/3.3.1
    URL_HASH SHA256=71F990F9FB4B004533B6859CE40729AF823B87FE691DD99CA084A7FD40DB54B9
)
FetchContent_MakeAvailable(SQLiteCpp)

# 6. GoogleTest / GoogleMock (use local system source if present, else locked v1.14.0)
if(DAILYCARD_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    if(EXISTS "/usr/src/googletest/CMakeLists.txt")
        add_subdirectory(/usr/src/googletest ${CMAKE_BINARY_DIR}/_deps/googletest-local EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(
            googletest
            URL https://codeload.github.com/google/googletest/tar.gz/refs/tags/v1.14.0
            URL_HASH SHA256=8AD598C73AD796E0D8280B082CEBD82A630D73E73CD3C70057938A6501BBA5D7
        )
        FetchContent_MakeAvailable(googletest)
    endif()

    if(NOT TARGET GTest::gtest AND TARGET gtest)
        add_library(GTest::gtest ALIAS gtest)
    endif()
    if(NOT TARGET GTest::gtest_main AND TARGET gtest_main)
        add_library(GTest::gtest_main ALIAS gtest_main)
    endif()
    if(NOT TARGET GTest::gmock AND TARGET gmock)
        add_library(GTest::gmock ALIAS gmock)
    endif()
endif()
