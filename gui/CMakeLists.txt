cmake_minimum_required(VERSION 3.21)
project(UnisonGUI LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# The release, separate from the engine's version. CI adds the Git revision.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS VERSION)
file(STRINGS VERSION VELOUNISON_VERSION LIMIT_COUNT 1)
set(VELOUNISON_REVISION "" CACHE STRING "Git revision shown in reports")

option(UNISON_GUI_BUILD_TESTS "Build Unison GUI unit and headless UI tests" ON)

# VeloUI submodule (builds only velo::velo library when added via add_subdirectory)
add_subdirectory(external/veloUI)

# Core UI logic library (zero VeloUI / SDL dependencies for fast headless Presenter tests)
add_library(unison_gui_core STATIC
    src/DesktopPreferences.cpp
    src/EngineProcess.cpp
    src/ErrorText.cpp
    src/SyncPresenter.cpp
    src/SyncProgress.cpp
    src/SyncReport.cpp
)
target_include_directories(unison_gui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(unison_gui_core PUBLIC
    VELOUNISON_VERSION="${VELOUNISON_VERSION}" VELOUNISON_REVISION="${VELOUNISON_REVISION}")
if(MINGW)
    target_compile_options(unison_gui_core PRIVATE -Wall -Wextra)
    # Every compiler runtime, or some toolchains need their libwinpthread-1.dll
    target_link_options(unison_gui_core PUBLIC -static)
endif()

# VeloUI view library (shared between unison-gui executable and offscreen UI tests)
add_library(unison_gui_view STATIC
    src/ReportDialogs.cpp
    src/SyncProgressWindow.cpp
    src/VeloSyncView.cpp
)
target_include_directories(unison_gui_view PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(unison_gui_view PUBLIC unison_gui_core velo::velo)
if(WIN32)
    target_link_libraries(unison_gui_view PUBLIC shell32 gdi32 user32)
endif()
if(MINGW)
    target_compile_options(unison_gui_view PRIVATE -Wall -Wextra)
endif()

# Desktop GUI executable
add_executable(unison-gui WIN32 src/main.cpp)
target_link_libraries(unison-gui PRIVATE unison_gui_view)
if(WIN32)
    enable_language(RC)
    string(REGEX MATCHALL "[0-9]+" VELOUNISON_NUMERIC "${VELOUNISON_VERSION}.0")
    list(SUBLIST VELOUNISON_NUMERIC 0 4 VELOUNISON_NUMERIC)
    list(JOIN VELOUNISON_NUMERIC "," VELOUNISON_NUMERIC)
    configure_file(src/app.rc.in app.rc @ONLY)
    target_sources(unison-gui PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
endif()
velo_copy_runtime_dlls(unison-gui)
add_custom_command(TARGET unison-gui POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/icons $<TARGET_FILE_DIR:unison-gui>/icons)

# Engine-only changes do not relink the GUI. Refresh the portable bundle too.
add_custom_target(unison_engine_bundle ALL
    DEPENDS unison-gui
    COMMAND ${CMAKE_COMMAND}
        -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/../_build/default/src/linktext${CMAKE_EXECUTABLE_SUFFIX}
        -DDST=$<TARGET_FILE_DIR:unison-gui>/unison${CMAKE_EXECUTABLE_SUFFIX}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_if_exists.cmake
    COMMAND ${CMAKE_COMMAND}
        -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/../_build/default/src/fsmonitor/windows/watcher${CMAKE_EXECUTABLE_SUFFIX}
        -DDST=$<TARGET_FILE_DIR:unison-gui>/unison-fsmonitor${CMAKE_EXECUTABLE_SUFFIX}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_if_exists.cmake)

if(UNISON_GUI_BUILD_TESTS)
    enable_testing()
    # Keep the portable application directory free of developer tools.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")

    add_executable(unison_json_tests tests/Json_test.cpp)
    target_include_directories(unison_json_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(MINGW)
        target_compile_options(unison_json_tests PRIVATE -Wall -Wextra)
        target_link_options(unison_json_tests PRIVATE -static-libgcc -static-libstdc++)
    endif()
    add_test(NAME unison_json_tests COMMAND unison_json_tests)

    add_executable(unison_presenter_tests tests/SyncPresenter_test.cpp)
    target_link_libraries(unison_presenter_tests PRIVATE unison_gui_core)
    if(MINGW)
        target_compile_options(unison_presenter_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_presenter_tests COMMAND unison_presenter_tests)

    add_executable(unison_progress_tests tests/SyncProgress_test.cpp)
    target_link_libraries(unison_progress_tests PRIVATE unison_gui_core)
    if(MINGW)
        target_compile_options(unison_progress_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_progress_tests COMMAND unison_progress_tests)

    add_executable(unison_compare_bench tests/Compare_bench.cpp)
    target_link_libraries(unison_compare_bench PRIVATE unison_gui_core)
    if(WIN32)
        target_link_libraries(unison_compare_bench PRIVATE psapi)
    endif()

    add_executable(unison_view_tests tests/VeloSyncView_test.cpp)
    target_link_libraries(unison_view_tests PRIVATE unison_gui_view)
    target_include_directories(unison_view_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/external/veloUI/tests/support)
    velo_copy_runtime_dlls(unison_view_tests)
    add_custom_command(TARGET unison_view_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/icons $<TARGET_FILE_DIR:unison_view_tests>/icons)
    if(MINGW)
        target_compile_options(unison_view_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_view_tests COMMAND unison_view_tests)
    add_executable(unison_report_tests tests/SyncReport_test.cpp)
    target_link_libraries(unison_report_tests PRIVATE unison_gui_core)
    if(MINGW)
        target_compile_options(unison_report_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_report_tests COMMAND unison_report_tests)

    add_executable(unison_progress_window_tests tests/SyncProgressWindow_test.cpp)
    target_link_libraries(unison_progress_window_tests PRIVATE unison_gui_view)
    target_include_directories(unison_progress_window_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/external/veloUI/tests/support)
    add_dependencies(unison_progress_window_tests unison_view_tests) # Copies the DLLs and icons
    if(MINGW)
        target_compile_options(unison_progress_window_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_progress_window_tests COMMAND unison_progress_window_tests)

    add_executable(unison_report_dialog_tests tests/ReportDialogs_test.cpp)
    target_link_libraries(unison_report_dialog_tests PRIVATE unison_gui_view)
    target_include_directories(unison_report_dialog_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/external/veloUI/tests/support)
    add_dependencies(unison_report_dialog_tests unison_view_tests) # Copies the DLLs and icons
    if(MINGW)
        target_compile_options(unison_report_dialog_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_report_dialog_tests COMMAND unison_report_dialog_tests)

    # 100,000 results through the real view. Prints timings without a threshold.
    add_test(NAME unison_view_large_review COMMAND unison_view_tests --large-review)

    add_executable(unison_engine_ipc_tests tests/EngineProcess_test.cpp)
    target_link_libraries(unison_engine_ipc_tests PRIVATE unison_gui_core)
    if(MINGW)
        target_compile_options(unison_engine_ipc_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME unison_engine_ipc_tests COMMAND unison_engine_ipc_tests
        --engine ${CMAKE_CURRENT_SOURCE_DIR}/../_build/default/src/linktext.exe)
endif()
