cmake_minimum_required(VERSION 3.20)
project(GlazeDock VERSION 1.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(WRITE "${CMAKE_CURRENT_SOURCE_DIR}/src/glazedock_version.hpp"
    "#pragma once\n#define GLAZEDOCK_VERSION L\"${PROJECT_VERSION}\"\n")

set(SOURCES
    src/main.cpp
    src/config_store.cpp
    src/app_scanner.cpp
    src/icon_cache.cpp
    src/render_device.cpp
    src/fullscreen_monitor.cpp
    src/system_status.cpp
    src/update_checker.cpp
    src/update_window.cpp
    src/control_center_window.cpp
    src/dock_window.cpp
    src/library_window.cpp
    src/app_controller.cpp
    src/self_test.cpp
    src/glazedock.rc
)

add_executable(GlazeDock WIN32 ${SOURCES})

target_compile_definitions(GlazeDock PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A000008
)

if(MSVC)
    target_compile_options(GlazeDock PRIVATE /utf-8 /W4)
else()
    target_compile_options(GlazeDock PRIVATE
        -finput-charset=UTF-8
        -fexec-charset=UTF-8
        -Wall
        -Wextra
        -Wno-unused-parameter
    )
    target_link_options(GlazeDock PRIVATE
        -mwindows
        -static
    )
endif()

target_link_libraries(GlazeDock PRIVATE
    d3d11
    dxgi
    d2d1
    dcomp
    dwrite
    windowscodecs
    imm32
    dwmapi
    ole32
    uuid
    dxguid
    shell32
    shlwapi
    gdi32
    user32
    comctl32
    psapi
    wlanapi
    bthprops
    dxva2
    wbemuuid
    oleaut32
    winhttp
    bcrypt
)
