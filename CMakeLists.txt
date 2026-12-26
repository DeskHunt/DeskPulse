cmake_minimum_required(VERSION 3.20)
project(DeskPulse VERSION 1.1.5 LANGUAGES CXX RC)
set(DESKPULSE_RELEASE_NAME "V.1.1.5")
set(DESKPULSE_OFFICIAL_REPO "DeskHunt/DeskPulse")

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

# Temporary install helper. It is built first, copied to a fixed path and
# embedded into DeskPulse.exe as RCDATA; it is extracted only when the user
# confirms an update installation.
add_executable(DeskPulseUpdater WIN32
    src/updater_helper.cpp
)
target_include_directories(DeskPulseUpdater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(DeskPulseUpdater PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
if (MSVC)
    target_compile_options(DeskPulseUpdater PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(DeskPulseUpdater PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
target_link_libraries(DeskPulseUpdater PRIVATE bcrypt version shell32 advapi32)
add_custom_command(TARGET DeskPulseUpdater POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:DeskPulseUpdater>" "${CMAKE_CURRENT_BINARY_DIR}/DeskPulseUpdater-embedded.exe"
)

add_executable(DeskPulse WIN32
    src/island.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/DeskPulse.rc"
)
add_dependencies(DeskPulse DeskPulseUpdater)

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
    bcrypt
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

# Pure-logic unit tests (no network, no UI). Not part of the portable EXE.
option(DESKPULSE_BUILD_TESTS "Build DeskPulse core unit tests" ON)
if (DESKPULSE_BUILD_TESTS)
    add_executable(DeskPulseCoreTests tests/test_core.cpp)
    target_include_directories(DeskPulseCoreTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(DeskPulseCoreTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if (MSVC)
        target_compile_options(DeskPulseCoreTests PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
        target_compile_definitions(DeskPulseCoreTests PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    enable_testing()
    add_test(NAME DeskPulseCoreTests COMMAND DeskPulseCoreTests)

    # Hardware / Core Audio availability probe (read-only; run manually).
    # Not a CTest because its result depends on the machine's audio endpoints.
    add_executable(DeskPulsePlatformProbe tests/platform_probe.cpp)
    target_include_directories(DeskPulsePlatformProbe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(DeskPulsePlatformProbe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(DeskPulsePlatformProbe PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(DeskPulsePlatformProbe PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(DeskPulsePlatformProbe PRIVATE ole32)

    # Development helper: changes the Windows default capture endpoint so
    # external mute/level synchronization can be checked in a running build.
    add_executable(DeskPulseAudioDefaultMicTool tests/audio_default_mic_tool.cpp)
    target_include_directories(DeskPulseAudioDefaultMicTool PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(DeskPulseAudioDefaultMicTool PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(DeskPulseAudioDefaultMicTool PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(DeskPulseAudioDefaultMicTool PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(DeskPulseAudioDefaultMicTool PRIVATE ole32)

    # Read-only Bluetooth battery/charging diagnostic probe.
    add_executable(DeskPulseBluetoothProbe tests/bluetooth_battery_probe.cpp)
    target_include_directories(DeskPulseBluetoothProbe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(DeskPulseBluetoothProbe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(DeskPulseBluetoothProbe PRIVATE /W3 /EHsc /permissive- /Zc:__cplusplus /utf-8)
    target_compile_definitions(DeskPulseBluetoothProbe PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(DeskPulseBluetoothProbe PRIVATE setupapi hid ole32 windowsapp)
endif()
