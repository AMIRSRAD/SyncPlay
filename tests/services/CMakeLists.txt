# The app services with the app's real classes, everything except main().
#   services_tests         logic, two-process hand-over, updates and web services against a local server
#   services_window_tests  the real window, on a private desktop nobody sees
find_package(Qt6 REQUIRED COMPONENTS Test)
set(R ${CMAKE_SOURCE_DIR})
file(GLOB SERVICES_SOURCES CONFIGURE_DEPENDS ${R}/src/app/*.cpp ${R}/src/player/*.cpp ${R}/src/session/*.cpp
        ${R}/src/library/*.cpp ${R}/src/platform/*.cpp ${R}/src/app/*.h ${R}/src/player/*.h ${R}/src/session/*.h
        ${R}/src/library/*.h ${R}/src/platform/*.h)
list(FILTER SERVICES_SOURCES EXCLUDE REGEX "/src/app/main\\.cpp$")
add_library(services_app STATIC ${SERVICES_SOURCES})
target_include_directories(services_app PUBLIC ${R} ${R}/src/app ${R}/src/player ${R}/src/session ${R}/src/library
        ${R}/src/platform ${MPV_ROOT}/include)
target_link_libraries(services_app PUBLIC syncplay_core Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickPrivate
        Qt6::GuiPrivate Qt6::Network ${MPV_ROOT}/lib/mpv.lib d3d11 dxgi dwmapi shell32 ole32 user32 gdi32 winhttp
        comdlg32 runtimeobject)
target_precompile_headers(services_app PRIVATE <QtCore/QtCore> <QtQml/QQmlEngine> <QtQuick/QQuickWindow>
        <functional> <memory> <string> <vector>)

foreach (t services_tests services_window_tests)
    add_executable(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE services_app Qt6::Test)
    target_compile_definitions(${t} PRIVATE SYNCPLAY_TEST_MEDIA="${PROJECT_SOURCE_DIR}/build/media"
            SYNCPLAY_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES TIMEOUT 120 ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${MPV_ROOT}/bin;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:LibDataChannel::LibDataChannel>")
endforeach ()
