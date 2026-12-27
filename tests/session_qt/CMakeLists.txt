# Session, Control, chat and people list against real SyncSession peers on loopback, with a
# made-up player, app and settings. `session_qt_tests` runs every case, each in its own process;
# `session_qt_tests <case>` runs one.
find_package(Qt6 REQUIRED COMPONENTS Test) # QSignalSpy
file(GLOB SESSION_SOURCES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/src/session/*.cpp ${PROJECT_SOURCE_DIR}/src/session/*.h)
list(FILTER SESSION_SOURCES EXCLUDE REGEX "/Voice\\.(cpp|h)$")
add_executable(session_qt_tests main.cpp Fakes.cpp Fakes.h TextTests.cpp ChatTests.cpp PeopleTests.cpp
        ControlTests.cpp RoomTests.cpp ${SESSION_SOURCES}
        ${PROJECT_SOURCE_DIR}/src/player/MpvPlayer.h ${PROJECT_SOURCE_DIR}/src/app/App.h ${PROJECT_SOURCE_DIR}/src/app/Settings.h)
set_target_properties(session_qt_tests PROPERTIES AUTOMOC ON)
target_include_directories(session_qt_tests PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/app
        ${PROJECT_SOURCE_DIR}/src/player ${PROJECT_SOURCE_DIR}/src/session)
target_link_libraries(session_qt_tests PRIVATE syncplay_core Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Network Qt6::Test
        LibDataChannel::LibDataChannel nlohmann_json::nlohmann_json crypt32)
target_precompile_headers(session_qt_tests PRIVATE <QtCore/QtCore> <QtQml/QQmlEngine> <QtQuick/QQuickWindow>
        <functional> <memory> <string> <vector>)
add_test(NAME session_qt COMMAND session_qt_tests)
set_tests_properties(session_qt PROPERTIES TIMEOUT 120
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin")
