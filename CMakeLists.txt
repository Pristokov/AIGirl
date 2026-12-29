# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Егор Пристоков/Pristokov

cmake_minimum_required(VERSION 3.20)
project(ai-girl VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    add_compile_options(-Wall -Wextra $<$<COMPILE_LANGUAGE:CXX>:-Wpedantic> -Wno-unused-parameter -O2)
endif()

if(WIN32)
    enable_language(RC)
elseif(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS deployment version")
    endif()
endif()

find_package(Threads REQUIRED)
if(WIN32)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SQLITE3_PKG REQUIRED IMPORTED_TARGET sqlite3)
    set(AIGIRL_SQLITE3_TARGET PkgConfig::SQLITE3_PKG)
else()
    find_package(SQLite3 REQUIRED)
    set(AIGIRL_SQLITE3_TARGET SQLite3::SQLite3)
endif()
find_path(NLOHMANN_JSON_INCLUDE_DIR nlohmann/json.hpp
    HINTS "$ENV{HOME}/.local/include" "/opt/homebrew/include" "/usr/local/include"
    REQUIRED)

if(NOT DEFINED AIGIRL_RUNTIME_DIR)
    if(WIN32 OR CMAKE_CROSSCOMPILING)
        set(AIGIRL_RUNTIME_DIR "${CMAKE_BINARY_DIR}/bin")
    else()
        set(AIGIRL_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/bin")
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    add_compile_options(/utf-8 /W4)
endif()

add_library(aigirl-codex-core STATIC
    src/session_state.cpp
    src/session_manager.cpp
    src/codex_event.cpp
    src/codex_watcher.cpp
)
target_include_directories(aigirl-codex-core PUBLIC include ${NLOHMANN_JSON_INCLUDE_DIR})
target_link_libraries(aigirl-codex-core PUBLIC ${AIGIRL_SQLITE3_TARGET} Threads::Threads)

add_executable(aigirl-codex src/codex_diagnostics.cpp src/characters/model_registry.cpp
    src/characters/catalog.cpp src/binding.cpp)
target_link_libraries(aigirl-codex PRIVATE aigirl-codex-core)
set_target_properties(aigirl-codex PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${AIGIRL_RUNTIME_DIR}")

include(CTest)
if(BUILD_TESTING)
    add_executable(session-state-tests tests/session_state_test.cpp)
    target_link_libraries(session-state-tests PRIVATE aigirl-codex-core)
    add_test(NAME aigirl-session-state COMMAND session-state-tests)

    add_executable(session-manager-tests tests/session_manager_test.cpp src/characters/model_registry.cpp
        src/characters/catalog.cpp src/binding.cpp)
    target_link_libraries(session-manager-tests PRIVATE aigirl-codex-core)
    add_test(NAME aigirl-session-manager COMMAND session-manager-tests)
    set_tests_properties(aigirl-session-manager PROPERTIES TIMEOUT 20)
endif()

set(AIGIRL_DESKTOP_DEFAULT OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32 OR APPLE)
    set(AIGIRL_DESKTOP_DEFAULT ON)
endif()
option(AIGIRL_BUILD_DESKTOP "Build the Qt6 desktop companion" ${AIGIRL_DESKTOP_DEFAULT})
option(AIGIRL_MACOS_BUNDLE "Package ai-girl as a macOS .app bundle" ${APPLE})

if(AIGIRL_BUILD_DESKTOP)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
    if(UNIX AND NOT APPLE)
        find_package(Qt6 QUIET COMPONENTS DBus)
        find_package(LayerShellQt REQUIRED)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
            pkg_check_modules(XCB QUIET IMPORTED_TARGET xcb xcb-randr)
            pkg_check_modules(XCB_SHAPE QUIET IMPORTED_TARGET xcb-shape)
            pkg_check_modules(DBUS1 QUIET IMPORTED_TARGET dbus-1)
        endif()
    endif()

    set(COMPOSITOR_IPC_SOURCES src/hyprland.cpp)
    if(APPLE)
        list(APPEND COMPOSITOR_IPC_SOURCES src/platform/macos/macos_desktop.mm)
    endif()
    add_library(aigirl-compositor-ipc STATIC ${COMPOSITOR_IPC_SOURCES})
    target_include_directories(aigirl-compositor-ipc PUBLIC include ${NLOHMANN_JSON_INCLUDE_DIR})
    if(WIN32)
        target_link_libraries(aigirl-compositor-ipc PUBLIC dwmapi user32)
    elseif(APPLE)
        set_source_files_properties(src/platform/macos/macos_desktop.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(aigirl-compositor-ipc PUBLIC
            "-framework Cocoa"
            "-framework CoreGraphics"
            "-framework Carbon"
            "-framework ApplicationServices"
            "-framework IOKit"
            "-weak_framework ServiceManagement"
        )
    else()
        if(XCB_FOUND)
            target_compile_definitions(aigirl-compositor-ipc PUBLIC AIGIRL_HAS_XCB=1)
            target_link_libraries(aigirl-compositor-ipc PUBLIC PkgConfig::XCB)
        endif()
        if(DBUS1_FOUND)
            target_compile_definitions(aigirl-compositor-ipc PUBLIC AIGIRL_HAS_DBUS=1)
            target_link_libraries(aigirl-compositor-ipc PUBLIC PkgConfig::DBUS1)
        endif()
    endif()

    set(SOURCES
        src/state.cpp
        src/audio.cpp
        src/autostart.cpp
        src/terminal_log.cpp
        src/binding.cpp
        src/bubble.cpp
        src/desktop_overlay.cpp
        src/particles.cpp
        include/portal_shortcuts.hpp
        src/portal_shortcuts.cpp
        src/characters/sprite.cpp
        src/characters/catalog.cpp
        src/characters/metadata.cpp
        src/characters/model_registry.cpp
        src/characters/registry.cpp
        src/antigravity_watcher.cpp
        src/claude_watcher.cpp
        src/deepseek_watcher.cpp
        src/watcher.cpp
        src/limits_client.cpp
        src/thread_status_client.cpp
        src/updater.cpp
        src/ipc_transport.cpp
        src/ipc.cpp
        src/metrics.cpp
        src/process.cpp
        src/window.cpp
        src/welcome_window.cpp
        src/welcome_pages.cpp
        src/whats_new.cpp
        src/panel_ui.cpp
        src/palette_editor.cpp
        src/palette.cpp
        src/theme_manager.cpp
        src/app.cpp
        src/main.cpp
    )

    if(WIN32)
        list(APPEND SOURCES assets/aigirl.rc)
    elseif(APPLE)
        list(APPEND SOURCES src/platform/macos/macos_overlay.mm)
        set_source_files_properties(src/platform/macos/macos_overlay.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        if(AIGIRL_MACOS_BUNDLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/aigirl.icns")
            list(APPEND SOURCES packaging/macos/aigirl.icns)
            set_source_files_properties(packaging/macos/aigirl.icns PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
        endif()
    endif()

    set(AIGIRL_DISPLAY_VERSION "v0.1.0-OB")

    option(AIGIRL_EMBED_UPDATER_TOKEN "Embed local read-only GitHub updater token (obfuscated) if present" OFF)
    set(AIGIRL_UPDATER_TOKEN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/.aigirl-updater-token" CACHE FILEPATH "Path to local updater token file (never committed)")
    set(_aigirl_updater_tok "")
    if(AIGIRL_EMBED_UPDATER_TOKEN)
        if(DEFINED ENV{AIGIRL_UPDATER_TOKEN} AND NOT "$ENV{AIGIRL_UPDATER_TOKEN}" STREQUAL "")
            set(_aigirl_updater_tok "$ENV{AIGIRL_UPDATER_TOKEN}")
        elseif(EXISTS "${AIGIRL_UPDATER_TOKEN_FILE}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AIGIRL_UPDATER_TOKEN_FILE}")
            file(READ "${AIGIRL_UPDATER_TOKEN_FILE}" _aigirl_updater_tok)
        endif()
        string(STRIP "${_aigirl_updater_tok}" _aigirl_updater_tok)
    endif()
    set(_aigirl_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${_aigirl_gen_dir}")
    set(_aigirl_tok_hdr "${_aigirl_gen_dir}/embedded_updater_token.hpp")
    if(NOT "${_aigirl_updater_tok}" STREQUAL "")
        set(_aigirl_tok_tmp "${_aigirl_gen_dir}/embedded_updater_token.raw")
        file(WRITE "${_aigirl_tok_tmp}" "${_aigirl_updater_tok}")
        file(READ "${_aigirl_tok_tmp}" _aigirl_tok_hex HEX)
        file(REMOVE "${_aigirl_tok_tmp}")
        string(LENGTH "${_aigirl_tok_hex}" _aigirl_tok_hex_len)
        math(EXPR _aigirl_tok_len "${_aigirl_tok_hex_len} / 2")
        string(RANDOM LENGTH 64 ALPHABET "0123456789abcdef" _aigirl_mask_hex)
        set(_aigirl_mask_init "")
        set(_aigirl_data_init "")
        foreach(_mi RANGE 0 31)
            math(EXPR _mo "${_mi} * 2")
            string(SUBSTRING "${_aigirl_mask_hex}" ${_mo} 2 _mb)
            if(_mi GREATER 0)
                string(APPEND _aigirl_mask_init ", ")
            endif()
            string(APPEND _aigirl_mask_init "0x${_mb}")
        endforeach()
        math(EXPR _last_idx "${_aigirl_tok_len} - 1")
        foreach(_i RANGE 0 ${_last_idx})
            math(EXPR _bo "${_i} * 2")
            math(EXPR _ko "(${_i} % 32) * 2")
            string(SUBSTRING "${_aigirl_tok_hex}" ${_bo} 2 _bb)
            string(SUBSTRING "${_aigirl_mask_hex}" ${_ko} 2 _kb)
            math(EXPR _xor_val "(0x${_bb} ^ 0x${_kb} ^ ((${_i} * 37 + 19) & 0xFF)) & 0xFF")
            if(_i GREATER 0)
                string(APPEND _aigirl_data_init ", ")
            endif()
            string(APPEND _aigirl_data_init "${_xor_val}")
        endforeach()
        file(WRITE "${_aigirl_tok_hdr}"
"// Auto-generated at configure time. Never commit.\n"
"#pragma once\n"
"#include <cstddef>\n"
"#include <cstdint>\n"
"#include <string>\n"
"#define AIGIRL_HAS_EMBEDDED_UPDATER_TOKEN 1\n"
"namespace aigirl::embedded {\n"
"inline std::string updater_token() {\n"
"    static constexpr std::uint8_t kMask[32] = {${_aigirl_mask_init}};\n"
"    static constexpr std::uint8_t kData[${_aigirl_tok_len}] = {${_aigirl_data_init}};\n"
"    std::string out;\n"
"    out.resize(${_aigirl_tok_len});\n"
"    for (std::size_t i = 0; i < ${_aigirl_tok_len}; ++i) {\n"
"        const volatile std::uint8_t d = kData[i];\n"
"        const volatile std::uint8_t m = kMask[i % 32];\n"
"        out[i] = static_cast<char>((d ^ m ^ static_cast<std::uint8_t>((i * 37 + 19) & 0xFF)) & 0xFF);\n"
"    }\n"
"    return out;\n"
"}\n"
"} // namespace aigirl::embedded\n"
        )
        message(STATUS "AIGirl updater: embedded obfuscated fallback token enabled (${_aigirl_tok_len} bytes)")
    else()
        file(WRITE "${_aigirl_tok_hdr}"
"// Auto-generated at configure time. Never commit.\n"
"#pragma once\n"
"#include <string>\n"
"#define AIGIRL_HAS_EMBEDDED_UPDATER_TOKEN 0\n"
"namespace aigirl::embedded {\n"
"inline std::string updater_token() { return {}; }\n"
"} // namespace aigirl::embedded\n"
        )
        message(STATUS "AIGirl updater: no embedded fallback token (public mode)")
    endif()
    unset(_aigirl_updater_tok)
    unset(_aigirl_tok_hex)
    unset(_aigirl_mask_hex)
    unset(_aigirl_mask_init)
    unset(_aigirl_data_init)
    if(APPLE AND AIGIRL_MACOS_BUNDLE)
        set(AIGIRL_MACOS_DEPLOYMENT_TARGET "${CMAKE_OSX_DEPLOYMENT_TARGET}")
        if(NOT AIGIRL_MACOS_DEPLOYMENT_TARGET)
            set(AIGIRL_MACOS_DEPLOYMENT_TARGET "12.0")
        endif()
        set(AIGIRL_BUNDLE_EXECUTABLE "AIGirl")
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in"
            "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
            @ONLY
        )
        add_executable(ai-girl MACOSX_BUNDLE ${SOURCES})
        set_target_properties(ai-girl PROPERTIES
            OUTPUT_NAME "AIGirl"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
            MACOSX_BUNDLE_BUNDLE_NAME "AIGirl"
            MACOSX_BUNDLE_GUI_IDENTIFIER "io.aigirl.app"
            MACOSX_BUNDLE_BUNDLE_VERSION "${AIGIRL_DISPLAY_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            MACOSX_BUNDLE_ICON_FILE "aigirl.icns"
        )
    else()
        add_executable(ai-girl ${SOURCES})
    endif()
    target_compile_definitions(ai-girl PRIVATE AIGIRL_VERSION="${AIGIRL_DISPLAY_VERSION}")

    target_include_directories(ai-girl PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/include/characters
        ${_aigirl_gen_dir}
        ${NLOHMANN_JSON_INCLUDE_DIR}
    )

    target_link_libraries(ai-girl PRIVATE
        aigirl-codex-core
        aigirl-compositor-ipc
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
        Threads::Threads
        ${AIGIRL_SQLITE3_TARGET}
    )
    if(Qt6DBus_FOUND AND UNIX AND NOT APPLE)
        target_compile_definitions(ai-girl PRIVATE AIGIRL_HAS_QT_DBUS=1)
        target_link_libraries(ai-girl PRIVATE Qt6::DBus)
    endif()
    if(WIN32)
        target_link_libraries(ai-girl PRIVATE dwmapi winmm psapi shell32 comctl32 ole32 uuid gdi32 user32)
        if(MINGW)
            target_link_options(ai-girl PRIVATE -mwindows)
        endif()
    elseif(APPLE)
        target_link_libraries(ai-girl PRIVATE
            "-framework Cocoa"
            "-framework AppKit"
            "-framework QuartzCore"
        )
    else()
        target_link_libraries(ai-girl PRIVATE LayerShellQt::Interface m)
        if(WAYLAND_CLIENT_FOUND)
            target_compile_definitions(ai-girl PRIVATE AIGIRL_HAS_WAYLAND_CLIENT=1)
            target_link_libraries(ai-girl PRIVATE PkgConfig::WAYLAND_CLIENT)
        endif()
        if(XCB_SHAPE_FOUND)
            target_compile_definitions(ai-girl PRIVATE AIGIRL_HAS_XCB_SHAPE=1)
            target_link_libraries(ai-girl PRIVATE PkgConfig::XCB_SHAPE)
        endif()
    endif()

    set_target_properties(ai-girl PROPERTIES
        AUTOMOC ON
        RUNTIME_OUTPUT_DIRECTORY "${AIGIRL_RUNTIME_DIR}"
    )

    set(MONITOR_SOURCES
        src/monitor.cpp
        src/binding.cpp
        src/process.cpp
    )
    if(WIN32)
        list(APPEND MONITOR_SOURCES assets/aigirl.rc)
    endif()
    add_executable(aigirl-monitor ${MONITOR_SOURCES})
    target_include_directories(aigirl-monitor PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
    target_link_libraries(aigirl-monitor PRIVATE aigirl-compositor-ipc Threads::Threads)
    if(WIN32)
        target_link_libraries(aigirl-monitor PRIVATE psapi dwmapi shell32 user32)
        if(MINGW)
            target_link_options(aigirl-monitor PRIVATE -mwindows)
        endif()
    endif()
    set_target_properties(aigirl-monitor PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AIGIRL_RUNTIME_DIR}"
    )

    file(MAKE_DIRECTORY "${AIGIRL_RUNTIME_DIR}")
    if(NOT WIN32)
        configure_file(scripts/agy-wrapper "${AIGIRL_RUNTIME_DIR}/agy-wrapper" COPYONLY)
        configure_file(scripts/codex-wrapper "${AIGIRL_RUNTIME_DIR}/codex-wrapper" COPYONLY)
    endif()

    if(BUILD_TESTING)
        add_executable(palette-tests tests/palette_test.cpp src/palette.cpp src/theme_manager.cpp
            src/characters/catalog.cpp src/binding.cpp)
        target_include_directories(palette-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(palette-tests PRIVATE Qt6::Gui Qt6::Core Threads::Threads)
        add_test(NAME aigirl-palettes COMMAND palette-tests "${CMAKE_CURRENT_SOURCE_DIR}/sprites"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/themes.json")
        set_tests_properties(aigirl-palettes PROPERTIES TIMEOUT 20)

        add_executable(binding-tests tests/binding_test.cpp src/binding.cpp src/characters/catalog.cpp)
        target_include_directories(binding-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        add_test(NAME aigirl-binding COMMAND binding-tests)

        add_executable(metadata-tests tests/metadata_test.cpp src/characters/metadata.cpp
            src/characters/catalog.cpp src/binding.cpp)
        target_include_directories(metadata-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        add_test(NAME aigirl-metadata COMMAND metadata-tests "${CMAKE_CURRENT_SOURCE_DIR}/assets/models_metadata.json")

        if(NOT WIN32)
            add_executable(autostart-tests tests/autostart_test.cpp src/autostart.cpp)
            target_include_directories(autostart-tests PRIVATE include)
            if(APPLE)
                target_link_libraries(autostart-tests PRIVATE aigirl-compositor-ipc)
            endif()
            add_test(NAME aigirl-autostart-unit COMMAND autostart-tests)
        endif()

        add_executable(antigravity-watcher-tests tests/antigravity_watcher_test.cpp src/antigravity_watcher.cpp src/session_state.cpp)
        target_include_directories(antigravity-watcher-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(antigravity-watcher-tests PRIVATE ${AIGIRL_SQLITE3_TARGET})
        add_test(NAME aigirl-antigravity-watcher COMMAND antigravity-watcher-tests)

        add_executable(codex-watcher-tests tests/codex_watcher_test.cpp)
        target_link_libraries(codex-watcher-tests PRIVATE aigirl-codex-core)
        add_test(NAME aigirl-codex-watcher COMMAND codex-watcher-tests)

        add_executable(claude-watcher-tests tests/claude_watcher_test.cpp src/claude_watcher.cpp
            src/process.cpp src/binding.cpp src/session_state.cpp)
        target_include_directories(claude-watcher-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        add_test(NAME aigirl-claude-watcher COMMAND claude-watcher-tests)

        add_executable(deepseek-watcher-tests tests/deepseek_watcher_test.cpp src/deepseek_watcher.cpp
            src/session_state.cpp)
        target_include_directories(deepseek-watcher-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        add_test(NAME aigirl-deepseek-watcher COMMAND deepseek-watcher-tests)

        add_executable(unified-watcher-tests tests/unified_watcher_test.cpp
            src/watcher.cpp src/antigravity_watcher.cpp src/claude_watcher.cpp src/deepseek_watcher.cpp
            src/binding.cpp src/process.cpp src/characters/catalog.cpp src/characters/model_registry.cpp)
        target_include_directories(unified-watcher-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(unified-watcher-tests PRIVATE aigirl-codex-core aigirl-compositor-ipc)
        add_test(NAME aigirl-unified-watcher COMMAND unified-watcher-tests)

        if(UNIX AND NOT APPLE)
            add_executable(compositor-tests tests/compositor_test.cpp src/binding.cpp)
            target_include_directories(compositor-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
            target_link_libraries(compositor-tests PRIVATE aigirl-compositor-ipc Threads::Threads)
            add_test(NAME aigirl-compositor COMMAND compositor-tests)
            set_tests_properties(aigirl-compositor PROPERTIES TIMEOUT 15)
        endif()

        add_executable(process-tests tests/process_test.cpp src/process.cpp src/binding.cpp)
        target_include_directories(process-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        add_test(NAME aigirl-process COMMAND process-tests)

        add_executable(thread-status-tests tests/thread_status_client_test.cpp src/thread_status_client.cpp)
        target_link_libraries(thread-status-tests PRIVATE aigirl-codex-core Qt6::Network Qt6::Core)
        add_test(NAME aigirl-app-server-local COMMAND thread-status-tests)
        set_tests_properties(aigirl-app-server-local PROPERTIES TIMEOUT 10)

        add_executable(limits-client-tests tests/limits_client_test.cpp src/limits_client.cpp)
        target_include_directories(limits-client-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(limits-client-tests PRIVATE Threads::Threads)
        add_test(NAME aigirl-account-limits COMMAND limits-client-tests)
        set_tests_properties(aigirl-account-limits PROPERTIES TIMEOUT 10)

        add_executable(updater-tests tests/updater_test.cpp src/updater.cpp src/terminal_log.cpp)
        target_include_directories(updater-tests PRIVATE include ${_aigirl_gen_dir} ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(updater-tests PRIVATE Qt6::Network Qt6::Core)
        add_test(NAME aigirl-updater COMMAND updater-tests)
        set_tests_properties(aigirl-updater PROPERTIES TIMEOUT 10)

        add_executable(ipc-transport-tests tests/ipc_transport_test.cpp src/ipc_transport.cpp)
        target_include_directories(ipc-transport-tests PRIVATE include ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(ipc-transport-tests PRIVATE Threads::Threads)
        add_test(NAME aigirl-ipc-transport COMMAND ipc-transport-tests)

        add_executable(demo-timeline-tests tests/demo_timeline_test.cpp)
        target_include_directories(demo-timeline-tests PRIVATE include)
        add_test(NAME aigirl-demo-timeline COMMAND demo-timeline-tests)
        set_tests_properties(aigirl-ipc-transport aigirl-demo-timeline PROPERTIES TIMEOUT 15)

        add_executable(sprite-tests tests/sprite_test.cpp src/characters/catalog.cpp
            src/characters/registry.cpp src/characters/sprite.cpp src/binding.cpp)
        target_include_directories(sprite-tests PRIVATE include include/characters ${NLOHMANN_JSON_INCLUDE_DIR})
        target_link_libraries(sprite-tests PRIVATE Qt6::Gui Qt6::Core)
        add_test(NAME aigirl-sprites COMMAND sprite-tests "${CMAKE_CURRENT_SOURCE_DIR}/sprites")

        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME aigirl-autostart COMMAND ${Python3_EXECUTABLE}
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/monitor_smoke.py" $<TARGET_FILE:aigirl-monitor>)
        endif()
    endif()
endif()
