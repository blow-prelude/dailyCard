if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use the x64 MSVC toolchain for the Windows desktop host")
endif()

FetchContent_Declare(webview2
    URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3537.50/microsoft.web.webview2.1.0.3537.50.nupkg
    URL_HASH SHA256=5EA526BBD728ADDA0DA4D31219267E96460494A427E4894C4E09D9F320F4B9AA
)
FetchContent_MakeAvailable(webview2)
set(webview2_native "${webview2_SOURCE_DIR}/build/native")

add_library(dc_platform_win32 STATIC
    workspace.cpp
    desktop.cpp
    edge_host.cpp
    system_tray.cpp
    web_client.cpp
    window_surface.cpp
)
target_include_directories(dc_platform_win32 PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(dc_platform_win32 SYSTEM PRIVATE "${webview2_native}/include")
target_compile_definitions(dc_platform_win32 PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00
    DAILYCARD_WORKSPACE=L"${PROJECT_SOURCE_DIR}"
)
target_compile_options(dc_platform_win32 PRIVATE ${DAILYCARD_WARNINGS})
target_link_libraries(dc_platform_win32
    PUBLIC dc_contracts
    PRIVATE "${webview2_native}/x64/WebView2LoaderStatic.lib"
            user32 shell32 advapi32 gdi32 ole32 shlwapi version crypt32 dwmapi winhttp
)
