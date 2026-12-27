# The Qt side of a call (src/session/Voice.cpp): with a pretend room, and through the real core
# on loopback. The sound devices are always pretend ones.
qt_add_executable(voice_qt_tests voice_qt_tests.cpp voice_fakes.h
        ${PROJECT_SOURCE_DIR}/src/session/Voice.cpp ${PROJECT_SOURCE_DIR}/src/session/Voice.h
        ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/Settings.h
        ${PROJECT_SOURCE_DIR}/src/platform/Secrets.cpp)
target_compile_definitions(voice_qt_tests PRIVATE VOICE_WITHOUT_APP)
target_include_directories(voice_qt_tests PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/app
        ${PROJECT_SOURCE_DIR}/src/session ${PROJECT_SOURCE_DIR}/src/platform)
target_link_libraries(voice_qt_tests PRIVATE syncplay_core Qt6::Core Qt6::Gui Qt6::Qml Qt6::Network
        LibDataChannel::LibDataChannel nlohmann_json::nlohmann_json crypt32)
add_test(NAME voice_qt_tests COMMAND voice_qt_tests)
set_tests_properties(voice_qt_tests PROPERTIES TIMEOUT 90
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/bin")
