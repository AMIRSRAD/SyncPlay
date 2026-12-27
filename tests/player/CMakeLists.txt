# The player against real mpv and a real (off-screen) window, with small stand-ins for the
# services other people own.
file(GLOB PLAYER_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/player/*.cpp ${CMAKE_SOURCE_DIR}/src/player/*.h)
foreach (n player_tests player_bench)
    qt_add_executable(${n} ${n}.cpp harness.h fakes.cpp ${PLAYER_SOURCES} ${CMAKE_SOURCE_DIR}/src/app/App.h
            ${CMAKE_SOURCE_DIR}/src/app/Settings.h ${CMAKE_SOURCE_DIR}/src/app/Settings.cpp ${CMAKE_SOURCE_DIR}/src/platform/Secrets.cpp ${CMAKE_SOURCE_DIR}/src/library/Library.h)
    target_include_directories(${n} PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/app
            ${CMAKE_SOURCE_DIR}/src/player ${CMAKE_SOURCE_DIR}/src/session ${CMAKE_SOURCE_DIR}/src/library ${CMAKE_SOURCE_DIR}/src/platform ${MPV_ROOT}/include)
    target_compile_definitions(${n} PRIVATE TEST_MEDIA="${PROJECT_SOURCE_DIR}/build/media" TEST_CLIPS="${CMAKE_CURRENT_SOURCE_DIR}/media")
    target_link_libraries(${n} PRIVATE syncplay_core Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickPrivate Qt6::GuiPrivate Qt6::Network
            ${MPV_ROOT}/lib/mpv.lib d3d11 dxgi user32 psapi)
endforeach ()
add_test(NAME player_tests COMMAND player_tests)
# Stands in for yt-dlp: answers with a clip of the test's own server.
add_executable(player_fake_ytdlp fake_ytdlp.cpp)
add_dependencies(player_tests player_fake_ytdlp)
target_compile_definitions(player_tests PRIVATE FAKE_YTDLP="$<TARGET_FILE:player_fake_ytdlp>")
