add_executable(dailycard_app
    main.cpp
)

if(WIN32)
    set_target_properties(dailycard_app PROPERTIES WIN32_EXECUTABLE TRUE OUTPUT_NAME DailyCard)
    target_link_options(dailycard_app PRIVATE /ENTRY:mainCRTStartup)
    target_link_libraries(dailycard_app PRIVATE dc_platform_win32)
else()
    target_link_libraries(dailycard_app PRIVATE dc_platform_linux)
endif()

target_link_libraries(dailycard_app
    PRIVATE dc_presentation
            dc_domain
            dc_persistence
            dc_gateway
            dc_infra
            Threads::Threads
)

target_compile_options(dailycard_app PRIVATE ${DAILYCARD_WARNINGS})
