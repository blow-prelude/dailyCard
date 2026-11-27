find_package(PkgConfig REQUIRED)
find_package(X11 REQUIRED)

pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
pkg_check_modules(APPINDICATOR REQUIRED IMPORTED_TARGET ayatana-appindicator3-0.1)

# Prefer system webkit2gtk-4.1.pc; if runtime libs are installed without -dev package,
# automatically stage matching Ubuntu dev headers into build/_deps/webkit-sysroot.
pkg_check_modules(WEBKIT2GTK QUIET IMPORTED_TARGET webkit2gtk-4.1)

if(NOT WEBKIT2GTK_FOUND)
    find_library(WEBKIT2GTK_RUNTIME_SO NAMES webkit2gtk-4.1 libwebkit2gtk-4.1.so.0
                 PATHS /usr/lib/x86_64-linux-gnu /usr/lib64 /usr/lib)
    find_library(JSC_RUNTIME_SO NAMES javascriptcoregtk-4.1 libjavascriptcoregtk-4.1.so.0
                 PATHS /usr/lib/x86_64-linux-gnu /usr/lib64 /usr/lib)
    find_library(SOUP3_RUNTIME_SO NAMES soup-3.0 libsoup-3.0.so.0
                 PATHS /usr/lib/x86_64-linux-gnu /usr/lib64 /usr/lib)

    if(NOT WEBKIT2GTK_RUNTIME_SO OR NOT JSC_RUNTIME_SO)
        message(FATAL_ERROR "WebKit2GTK 4.1 runtime libraries not found on system")
    endif()

    set(DC_WEBKIT_SYSROOT "${CMAKE_BINARY_DIR}/_deps/webkit-sysroot")
    if(NOT EXISTS "${DC_WEBKIT_SYSROOT}/usr/include/webkitgtk-4.1/webkit2/webkit2.h")
        set(DC_WEBKIT_DEB_DIR "${CMAKE_BINARY_DIR}/_deps/webkit-debs")
        file(MAKE_DIRECTORY "${DC_WEBKIT_DEB_DIR}" "${DC_WEBKIT_SYSROOT}")
        execute_process(
            COMMAND bash -c "apt-get download libwebkit2gtk-4.1-dev libjavascriptcoregtk-4.1-dev libsoup-3.0-dev && for f in *.deb; do dpkg-deb -x \"$f\" \"${DC_WEBKIT_SYSROOT}\"; done"
            WORKING_DIRECTORY "${DC_WEBKIT_DEB_DIR}"
            RESULT_VARIABLE DC_WEBKIT_DL_RES
        )
        if(NOT DC_WEBKIT_DL_RES EQUAL 0)
            message(FATAL_ERROR "Failed staging libwebkit2gtk-4.1-dev headers into ${DC_WEBKIT_SYSROOT}")
        endif()
    endif()

    add_library(dc_webkit2gtk_imported INTERFACE)
    target_include_directories(dc_webkit2gtk_imported SYSTEM INTERFACE
        "${DC_WEBKIT_SYSROOT}/usr/include/webkitgtk-4.1"
        "${DC_WEBKIT_SYSROOT}/usr/include/libsoup-3.0"
    )
    target_link_libraries(dc_webkit2gtk_imported INTERFACE
        "${WEBKIT2GTK_RUNTIME_SO}"
        "${JSC_RUNTIME_SO}"
        $<$<BOOL:${SOUP3_RUNTIME_SO}>:${SOUP3_RUNTIME_SO}>
    )
    add_library(PkgConfig::WEBKIT2GTK ALIAS dc_webkit2gtk_imported)
endif()

add_library(dc_platform_linux STATIC
    xdg_platform_paths.cpp
    flock_single_instance.cpp
    gtk_application_loop.cpp
    gdk_screen_metrics.cpp
    ayatana_system_tray.cpp
    webkit_gtk_webview_host.cpp
    gtk_x11_window_surface.cpp
)

target_include_directories(dc_platform_linux
    PUBLIC  ${PROJECT_SOURCE_DIR}/src
)

target_compile_definitions(dc_platform_linux
    PRIVATE DAILYCARD_SOURCE_RESOURCE_DIR="${PROJECT_SOURCE_DIR}/resources"
            DAILYCARD_SOURCE_WEBUI_DIST_DIR="${PROJECT_SOURCE_DIR}/web-ui/dist"
)

target_link_libraries(dc_platform_linux
    PUBLIC  dc_contracts
    PRIVATE PkgConfig::GTK3
            PkgConfig::WEBKIT2GTK
            PkgConfig::APPINDICATOR
            X11::X11
            nlohmann_json::nlohmann_json
)

target_compile_options(dc_platform_linux PRIVATE -Wall -Wextra -Wpedantic -Wno-deprecated-declarations)
