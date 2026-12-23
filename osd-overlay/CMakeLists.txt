cmake_minimum_required(VERSION 3.20)
project(osd-overlay LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)
dotfiles_add_common_qt()
# LayerShellQt is a KDE Wayland layer-shell component: only the OSD window needs it, the
# unit tests below are pure logic. Keep it optional so CI images without the KDE dev stack
# can still configure, compile and run the tests.
find_package(LayerShellQt QUIET)

set(OSD_OVERLAY_SOURCES
    src/main.cpp
    src/controller.cpp
    src/controller.h
    src/osd_window.cpp
    src/osd_window.h
    src/mic_osd.cpp
    src/mic_osd.h
    src/media_osd.cpp
    src/media_osd.h
    src/media_command.cpp
    src/media_command.h
    src/pipe_source.cpp
    src/pipe_source.h
    src/quit_signal.cpp
    src/quit_signal.h
)

if(LayerShellQt_FOUND)
    add_executable(osd-overlay ${OSD_OVERLAY_SOURCES})
    dotfiles_default_options(osd-overlay)
    dotfiles_optional_lto(osd-overlay)
    target_include_directories(osd-overlay PRIVATE src)

    target_link_libraries(osd-overlay PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        common-qt-core
        common-qt-ui
        LayerShellQt::Interface
    )

    install(TARGETS osd-overlay DESTINATION bin)
else()
    message(STATUS "LayerShellQt not found: skipping the osd-overlay executable (tests still built)")
    # Keep the target name in the shared superbuild (make/superbuild.mk builds
    # <app>/all), so `make -C osd-overlay build` resolves on a machine without
    # LayerShellQt instead of failing with "unknown target".
    add_custom_target(osd-overlay
        COMMAND ${CMAKE_COMMAND} -E echo
                "osd-overlay: skipped, LayerShellQt is not installed"
        VERBATIM)
endif()

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(osd-overlay-tests
        tests/test_media_command.cpp
        src/media_command.cpp
        src/media_command.h
    )
    target_include_directories(osd-overlay-tests PRIVATE src)
    target_link_libraries(osd-overlay-tests PRIVATE Qt6::Core Qt6::Test common-qt-core)
    dotfiles_default_options(osd-overlay-tests)

    dotfiles_add_test(osd-overlay-tests osd-overlay-tests)
    dotfiles_test_build_target(osd-overlay-tests osd-overlay-tests)
endif()
