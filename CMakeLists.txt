cmake_minimum_required(VERSION 3.25)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

# Single source of truth for the app version (About page, installer, updates).
project(SyncPlay VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(MPV_ROOT "$ENV{SYNCPLAY_MPV}" CACHE PATH "libmpv SDK: include/ lib/ bin/") # see CMakePresets.json
option(SYNCPLAY_BUILD_TESTS "Build the tests" OFF)

add_compile_options(/utf-8 /permissive- /Zc:__cplusplus /W3 /MP4)
# RelWithDebInfo as fast and as clean as Release, only with a .pdb. Incremental linking patches the
# old .exe instead of writing a new one, and has produced one that crashed before main().
string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
foreach (kind EXE SHARED)
    string(REPLACE "/INCREMENTAL" "/INCREMENTAL:NO /OPT:REF /OPT:ICF" CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_${kind}_LINKER_FLAGS_RELWITHDEBINFO}")
endforeach ()
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui GuiPrivate Qml Quick QuickPrivate QuickControls2 Svg Network ShaderTools)
find_package(LibDataChannel CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(miniupnpc CONFIG REQUIRED)
find_package(Opus CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_path(MINIAUDIO_INCLUDE_DIRS "miniaudio.h" REQUIRED)
find_path(SPEEXDSP_INCLUDE_DIRS "speex/speex_echo.h" REQUIRED)
find_library(SPEEXDSP_LIBRARY NAMES speexdsp REQUIRED)
qt_standard_project_setup(REQUIRES 6.8)

# Portable session core: no Qt, no UI. Used by the app and by the tests.
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS core/*.cpp network/*.cpp sync/*.cpp src/voice/*.cpp)
add_library(syncplay_core STATIC ${CORE_SOURCES})
target_include_directories(syncplay_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
        PRIVATE ${MINIAUDIO_INCLUDE_DIRS} ${SPEEXDSP_INCLUDE_DIRS})
target_compile_definitions(syncplay_core PUBLIC SYNCPLAY_VERSION="${PROJECT_VERSION}")
target_link_libraries(syncplay_core PUBLIC LibDataChannel::LibDataChannel
        nlohmann_json::nlohmann_json
        PRIVATE miniupnpc::miniupnpc Opus::opus OpenSSL::Crypto ${SPEEXDSP_LIBRARY}
        ws2_32 iphlpapi winhttp dbghelp shell32 ole32 user32)

# SYNCPLAY_UI_DEMO swaps everything behind the UI for tests/ui_demo: the same interfaces with
# fixed people, films and messages, so the look can be checked without a film or a network.
option(SYNCPLAY_UI_DEMO "UI with demo content instead of the real services" OFF)
file(GLOB APP_HEADERS CONFIGURE_DEPENDS src/app/*.h src/player/*.h src/session/*.h src/library/*.h
        src/platform/*.h src/ui/*.h)
if (SYNCPLAY_UI_DEMO)
    file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp tests/ui_demo/*.cpp)
    list(FILTER APP_HEADERS EXCLUDE REGEX "src/player/(VideoSurface|FilmNode|PlayerPrivate)\\.h$")
else ()
    file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/app/*.cpp src/player/*.cpp src/session/*.cpp
            src/library/*.cpp src/platform/*.cpp src/ui/*.cpp)
endif ()
list(APPEND APP_SOURCES ${APP_HEADERS})
qt_add_executable(SyncPlay WIN32 ${APP_SOURCES} SyncPlay.rc)
set_source_files_properties(SyncPlay.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/SyncPlay.ico"
        COMPILE_DEFINITIONS "SYNCPLAY_VERSION_RC=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")

file(GLOB_RECURSE QML_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
foreach (f ${QML_FILES})
    get_filename_component(n ${f} NAME)
    set_source_files_properties(${f} PROPERTIES QT_RESOURCE_ALIAS ${n})
endforeach ()
set_source_files_properties(qml/theme/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
file(GLOB QML_RESOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
        qml/icons/*.svg qml/art/* qml/fonts/*.ttf assets/SyncPlay.png)
qt_add_qml_module(SyncPlay URI SyncPlay VERSION 2.0 RESOURCE_PREFIX /qt/qml
        QML_FILES ${QML_FILES} RESOURCES ${QML_RESOURCES} NO_PLUGIN)

file(GLOB SHADERS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
        qml/shaders/*.frag qml/shaders/*.vert)
if (SHADERS)
    qt_add_shaders(SyncPlay "syncplay_shaders" PREFIX "/" FILES ${SHADERS} HLSL 50)
endif ()

target_include_directories(SyncPlay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} src/app src/player
        src/session src/library src/platform src/ui ${MPV_ROOT}/include)
target_link_libraries(SyncPlay PRIVATE syncplay_core Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick
        Qt6::QuickPrivate Qt6::GuiPrivate Qt6::QuickControls2 Qt6::Svg Qt6::Network ${MPV_ROOT}/lib/mpv.lib
        d3d11 dxgi dwmapi shell32 ole32 user32 gdi32 winhttp comdlg32 runtimeobject)

if (SYNCPLAY_UI_DEMO)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    target_link_libraries(SyncPlay PRIVATE Qt6::Test)
    target_compile_definitions(SyncPlay PRIVATE SYNCPLAY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif ()
target_precompile_headers(SyncPlay PRIVATE <QtCore/QtCore> <QtQml/QQmlEngine> <QtQuick/QQuickWindow>
        <functional> <memory> <string> <vector>)
target_precompile_headers(syncplay_core PRIVATE <nlohmann/json.hpp> <rtc/rtc.hpp>
        <functional> <memory> <string> <vector>)

# libmpv asks for this file although we never use Vulkan: see there.
add_library(vulkan-1 SHARED src/platform/vulkan/vulkan-1.cpp)
set_target_properties(vulkan-1 PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} MSVC_RUNTIME_LIBRARY "")
target_link_options(vulkan-1 PRIVATE /NOENTRY /NODEFAULTLIB)
add_dependencies(SyncPlay vulkan-1)

add_custom_command(TARGET SyncPlay POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${MPV_ROOT}/bin/libmpv-2.dll $<TARGET_FILE_DIR:SyncPlay>/libmpv-2.dll)

if (SYNCPLAY_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif ()
