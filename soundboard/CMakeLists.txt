cmake_minimum_required(VERSION 3.20)
project(soundboard LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

# MIDI arrives from ALSA and playback from Qt Multimedia; neither has a
# common-qt counterpart to reuse.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Multimedia Network Test)
find_package(ALSA REQUIRED)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()
dotfiles_load_app_sources(soundboard SOUNDBOARD)
include(cmake/sources.cmake)

# One library for the window, the headless router and the suites: only the entry
# point differs between the two programs. A static library links just the objects
# a program references, so the router does not pull the widgets in.
set(SOUNDBOARD_SHARED_SOURCES ${SOUNDBOARD_CORE_SOURCES})
list(REMOVE_ITEM SOUNDBOARD_SHARED_SOURCES src/headless_main.cpp)

add_library(soundboard-core STATIC ${SOUNDBOARD_SHARED_SOURCES})
target_include_directories(soundboard-core PUBLIC src)
target_link_libraries(soundboard-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::Network
    ALSA::ALSA
    common-qt-ui
    common-qt-core
    dotfiles-qt
)
dotfiles_default_options(soundboard-core)
dotfiles_allow_sfinae_incomplete(soundboard-core)

add_executable(midi-soundboard ${SOUNDBOARD_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(midi-soundboard PRIVATE resources.qrc)
dotfiles_version_stamp(midi-soundboard RELEASE_COMPONENT soundboard
    SCOPES soundboard COMMON_QT_GROUPS core ui)
dotfiles_default_options(midi-soundboard)
dotfiles_allow_sfinae_incomplete(midi-soundboard)
dotfiles_optional_lto(midi-soundboard)
target_link_libraries(midi-soundboard PRIVATE soundboard-core)

add_executable(midi-soundboard-router src/headless_main.cpp)
dotfiles_default_options(midi-soundboard-router)
dotfiles_allow_sfinae_incomplete(midi-soundboard-router)
dotfiles_optional_lto(midi-soundboard-router)
target_link_libraries(midi-soundboard-router PRIVATE soundboard-core)

install(TARGETS midi-soundboard midi-soundboard-router DESTINATION bin)
install(FILES midi-soundboard.desktop DESTINATION share/applications OPTIONAL)
install(FILES midi-soundboard.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    dotfiles_add_qt_test(soundboard
        SOURCES tests/test_soundboard.cpp
        LIBRARIES soundboard-core
    )
    dotfiles_allow_sfinae_incomplete(soundboard)
endif()
