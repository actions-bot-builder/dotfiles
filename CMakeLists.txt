cmake_minimum_required(VERSION 3.20)
project(dotfiles-apps LANGUAGES C CXX)
set(DOTFILES_APPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ProjectDefaults)
include(Testing)

# include(Testing) pulls in CTest, which defines BUILD_TESTING and enables
# testing for this tree when it is on. Every subproject registers its tests
# under the same switch.

# The native app Makefiles configure this tree through make/superbuild.mk,
# so libs/common-qt and the shared objects are compiled once. System setup
# builds the KWin plugins separately against the installed KWin.
#
# The editor database is this same project configured into its own tree by
# the developer's VS Code tasks: -DCMAKE_BUILD_TYPE=Debug
# -DDOTFILES_BASIC_CHECKS=ON, on tmpfs or (where RAM builds are disabled, e.g.
# host-a) under dotfiles-apps/apps-ide. The compile_commands.json symlink in
# this checkout's root points at it. clangd parses only
# what that file tells it, so the cheapest useful shape is the one the IDE tree
# is configured with -- no optimisation passes, no LTO, -Wall only. Building
# anything still goes through the app Makefiles and the superbuild tree, which
# keeps the full warning surface.
if(DOTFILES_BASIC_CHECKS)
    set(COMMON_QT_BASIC_CHECKS ON)
endif()
if(DOTFILES_ENABLE_LTO)
    set(COMMON_QT_ENABLE_LTO ON)
endif()
add_subdirectory(libs/common-core)
set_property(GLOBAL PROPERTY DOTFILES_COMMON_CORE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/common-core")
add_subdirectory(libs/common-qt)
set_property(GLOBAL PROPERTY DOTFILES_COMMON_QT_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/common-qt")
add_subdirectory(libs/dotfiles-qt)

# BEGIN GENERATED: native-cpp-apps (scripts/gen-release-automation.py)
add_subdirectory(audio-editor)
add_subdirectory(cliphist-gui)
add_subdirectory(everything-search-gui)
add_subdirectory(gitgui)
add_subdirectory(kanata-viewer)
add_subdirectory(musicplayer)
add_subdirectory(mymedia)
add_subdirectory(osd-overlay)
add_subdirectory(pie_menu)
add_subdirectory(prompter)
add_subdirectory(soundboard)
add_subdirectory(style-debugger)
add_subdirectory(yek-prompt)
add_subdirectory(zettelkasten-app)
# END GENERATED: native-cpp-apps
