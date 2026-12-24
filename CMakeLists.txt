cmake_minimum_required(VERSION 3.20)
project(DeskPulse VERSION 1.0.0 LANGUAGES CXX RC)
set(DESKPULSE_RELEASE_NAME "V.1")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Single-file distribution: statically link the MSVC C/C++ runtime so the
# resulting DeskPulse.exe does not depend on the Visual C++ Redistributable
# DLLs (msvcp140.dll / vcruntime140.dll / vcruntime140_1.dll) next to it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Single source of truth for the application version (the resource script,
# DeskPulse.exe's VERSIONINFO and the Inno Setup script all use it).
set(DESKPULSE_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources")
set(DESKPULSE_ICON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons")
set(DESKPULSE_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/resources/DeskPulse.ico")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/DeskPulse.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/DeskPulse.rc"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/DeskPulseVersion.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/DeskPulseVersion.h"
    @ONLY
)

add_executable(DeskPulse WIN32
    src/island.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/DeskPulse.rc"
)

target_include_directories(DeskPulse PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${CMAKE_CURRENT_BINARY_DIR}")

target_compile_definitions(DeskPulse PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if (MSVC)
    target_compile_options(DeskPulse PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(DeskPulse PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

target_link_libraries(DeskPulse PRIVATE
    ole32
    oleaut32
    shcore
    d2d1
    dwrite
    dwmapi
    gdi32
    user32
    shell32
    runtimeobject
    windowscodecs
    setupapi
    winhttp
    pdh
    winmm
    crypt32
    ws2_32
    iphlpapi
    version
    propsys
    advapi32
    comctl32
    windowsapp
    mmdevapi
)

set_target_properties(DeskPulse PROPERTIES
    WIN32_EXECUTABLE TRUE
    OUTPUT_NAME "DeskPulse"
)
