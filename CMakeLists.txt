cmake_minimum_required(VERSION 3.20)
project(DailyCard VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DAILYCARD_BUILD_TESTS "Build DailyCard C++ unit tests" ON)
if(UNIX AND NOT APPLE)
    option(DAILYCARD_BUILD_LINUX_DESKTOP "Build L7 Linux desktop host and executable" ON)
else()
    option(DAILYCARD_BUILD_LINUX_DESKTOP "Build L7 Linux desktop host and executable" OFF)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Dependencies.cmake)

# Pure zero-third-party-header contracts interface target
add_library(dc_contracts INTERFACE)
target_include_directories(dc_contracts
    INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_subdirectory(src/infra)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/domain/CMakeLists.txt")
    add_subdirectory(src/domain)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/persistence/CMakeLists.txt")
    add_subdirectory(src/persistence)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gateway/CMakeLists.txt")
    add_subdirectory(src/gateway)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/presentation/CMakeLists.txt")
    add_subdirectory(src/presentation)
endif()

if(DAILYCARD_BUILD_LINUX_DESKTOP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux_x11/CMakeLists.txt")
    add_subdirectory(src/platform/linux_x11)
    add_subdirectory(src/app)
endif()

if(DAILYCARD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
