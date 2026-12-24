cmake_minimum_required(VERSION 3.21)
if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()

# Single source of truth for the app version: the About tab reads it via the
# SYNCPLAY_VERSION compile definition and packaging/build_installer.ps1 parses
# this line. Bump it here only.
project(SyncPlay VERSION 1.3.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(LibDataChannel CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(miniupnpc CONFIG REQUIRED)
find_path(MINIAUDIO_INCLUDE_DIRS "miniaudio.h")

set(MPV_ROOT "C:/packages/mpv" CACHE PATH "mpv root")

# Win32 + D3D11 ImGui migration target (Windows only)
if (WIN32)
    add_executable(SyncPlay
            src/main.cpp
            SyncPlay.rc
            platform/platform.cpp
            render/render_sw.cpp
            media/mpv_helpers.cpp
            media/opensubtitles.cpp
            ui/app_state.cpp
            ui/ui_helpers.cpp
            ui/panel_utils.cpp
            ui/panels.cpp
            platform/file_dialog.cpp
            core/utf.cpp
            core/crash_dump.cpp
            core/update_check.cpp
            core/net_proxy.cpp
            core/public_ip.cpp
            core/port_mapping.cpp
            sync/sync_session.cpp
            sync/sync_manager.cpp
            network/signaling_client.cpp
            network/signaling_server.cpp
            network/relay_voice.cpp
            )
endif()

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
add_library(imgui_vendor
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/imgui_demo.cpp
        )
target_include_directories(imgui_vendor PUBLIC ${IMGUI_DIR})
target_compile_definitions(imgui_vendor PUBLIC IMGUI_USE_WCHAR32)

if (WIN32)
    target_sources(SyncPlay PRIVATE
            ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
            ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
            )
endif()

if (WIN32)
    set_source_files_properties(SyncPlay.rc PROPERTIES
            OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/SyncPlay.ico")

    target_link_libraries(SyncPlay
            PRIVATE
            imgui_vendor
            LibDataChannel::LibDataChannel
            nlohmann_json::nlohmann_json
            miniupnpc::miniupnpc
            ws2_32
            ${MPV_ROOT}/lib/mpv.lib
            d3d11
            dxgi
            d2d1
            dwrite
            comdlg32
            ole32
            shell32
            user32
            gdi32
            iphlpapi
            dwmapi
            windowscodecs
            dbghelp
            winhttp
            )
endif()

if (WIN32)
    target_compile_definitions(SyncPlay PRIVATE RTC_STATIC NOMINMAX IMGUI_USE_WCHAR32
            SYNCPLAY_VERSION="${PROJECT_VERSION}")
endif()

if (WIN32)
    target_include_directories(SyncPlay
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${MPV_ROOT}/include
            ${IMGUI_DIR}
            ${MINIAUDIO_INCLUDE_DIRS}
            )
endif()

if (WIN32)
    set_target_properties(SyncPlay PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if (WIN32)
    add_custom_command(TARGET SyncPlay POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:SyncPlay>/assets
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/assets/SyncPlay.png
            $<TARGET_FILE_DIR:SyncPlay>/assets/SyncPlay.png
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/assets/SyncPlay.ico
            $<TARGET_FILE_DIR:SyncPlay>/assets/SyncPlay.ico)
endif()

# Session/protocol tests: loopback only, no window, no real settings touched.
#   cmake -DSYNCPLAY_BUILD_TESTS=ON ... ; ctest -j 8
option(SYNCPLAY_BUILD_TESTS "Build the session tests" OFF)
if (WIN32 AND SYNCPLAY_BUILD_TESTS)
    enable_testing()
    add_executable(session_tests
            tests/session_tests.cpp
            core/port_mapping.cpp
            core/utf.cpp
            network/relay_voice.cpp
            network/signaling_client.cpp
            network/signaling_server.cpp
            sync/sync_manager.cpp
            sync/sync_session.cpp
            ui/app_state.cpp)
    target_include_directories(session_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${MINIAUDIO_INCLUDE_DIRS})
    target_compile_definitions(session_tests PRIVATE RTC_STATIC NOMINMAX SYNCPLAY_TESTING)
    target_link_libraries(session_tests PRIVATE LibDataChannel::LibDataChannel
            nlohmann_json::nlohmann_json miniupnpc::miniupnpc iphlpapi ole32 shell32 user32 ws2_32)
    foreach (t malformed spoof takeover host_blip offline_queue host_restart wrong_code leave_host
               share slow_guest config guess_limit busy_port port_mapping
               dead_guests bad_url password_case url_offers voice_delay share_flow host_new_code
               pause_repeat)
        file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/tests/${t})
        add_test(NAME ${t} COMMAND session_tests ${t}
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/tests/${t})
        set_tests_properties(${t} PROPERTIES TIMEOUT 40)
    endforeach ()
endif()
