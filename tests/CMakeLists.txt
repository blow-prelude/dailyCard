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
