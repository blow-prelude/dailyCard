cmake_minimum_required(VERSION 3.20)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
if(CMAKE_HOST_WIN32)
    file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}" workspace)
    file(REAL_PATH "${CMAKE_CURRENT_BINARY_DIR}" build_dir)
    cmake_path(IS_PREFIX workspace "${build_dir}" NORMALIZE inside_workspace)
    if(workspace MATCHES "^[Cc]:" OR NOT inside_workspace)
        message(FATAL_ERROR "Build DailyCard within its workspace on a drive other than C:")
    endif()
endif()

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

if(MSVC)
    add_compile_options(/utf-8)
    set(DAILYCARD_WARNINGS /W4)
    # Some pinned projects still declare compatibility with CMake < 3.5.
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
else()
    set(DAILYCARD_WARNINGS -Wall -Wextra -Wpedantic)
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

if(WIN32)
    add_subdirectory(src/platform/win32)
    add_subdirectory(src/app)
elseif(DAILYCARD_BUILD_LINUX_DESKTOP)
    add_subdirectory(src/platform/linux_x11)
    add_subdirectory(src/app)
endif()

if(DAILYCARD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
