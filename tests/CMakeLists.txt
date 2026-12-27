# One file per owner: tests/<name>/CMakeLists.txt or tests/<name>_tests.cpp.
file(GLOB CORE_TESTS CONFIGURE_DEPENDS *_tests.cpp)
foreach (t ${CORE_TESTS})
    get_filename_component(n ${t} NAME_WE)
    add_executable(${n} ${t})
    target_link_libraries(${n} PRIVATE syncplay_core LibDataChannel::LibDataChannel nlohmann_json::nlohmann_json)
    add_test(NAME ${n} COMMAND ${n})
endforeach ()
# Tests of the Qt side link the app's own sources.
file(GLOB APP_TEST_DIRS CONFIGURE_DEPENDS */CMakeLists.txt)
foreach (f ${APP_TEST_DIRS})
    get_filename_component(d ${f} DIRECTORY)
    add_subdirectory(${d})
endforeach ()
