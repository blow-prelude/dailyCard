if(WIN32)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp")
    set(DAILYCARD_TEST_ENV "TEMP=${CMAKE_BINARY_DIR}/tmp;TMP=${CMAKE_BINARY_DIR}/tmp")
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/infra/CMakeLists.txt")
    add_subdirectory(infra)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/domain/CMakeLists.txt")
    add_subdirectory(domain)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/persistence/CMakeLists.txt")
    add_subdirectory(persistence)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/gateway/CMakeLists.txt")
    add_subdirectory(gateway)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/presentation/CMakeLists.txt")
    add_subdirectory(presentation)
endif()

if(WIN32 OR DAILYCARD_BUILD_LINUX_DESKTOP)
    add_subdirectory(platform)
endif()
