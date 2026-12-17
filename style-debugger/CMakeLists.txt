cmake_minimum_required(VERSION 3.20)
project(style-debugger LANGUAGES CXX)

# A standalone checkout of this app has no ../cmake (the monorepo build
# helpers), so it defaults to the installed CommonQt package and configures with
# no extra flags. Inside the monorepo the in-tree library stays the default.
if(NOT DEFINED STYLE_DEBUGGER_USE_INSTALLED_COMMONQT)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/ProjectDefaults.cmake")
        set(STYLE_DEBUGGER_USE_INSTALLED_COMMONQT OFF)
    else()
        set(STYLE_DEBUGGER_USE_INSTALLED_COMMONQT ON)
    endif()
endif()
option(STYLE_DEBUGGER_USE_INSTALLED_COMMONQT
    "Link the installed CommonQt CMake package instead of the in-tree library"
    ${STYLE_DEBUGGER_USE_INSTALLED_COMMONQT})

if(STYLE_DEBUGGER_USE_INSTALLED_COMMONQT)
    include(CTest)
    include(GNUInstallDirs)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    set(CMAKE_AUTOUIC ON)
else()
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
    include(ProjectDefaults)
    include(QtApp)
    include(Testing)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)

if(STYLE_DEBUGGER_USE_INSTALLED_COMMONQT)
    # No version pin: the package is compatible within a minor series, so a
    # version here would break this gallery on every bump for no benefit.
    find_package(CommonQt CONFIG REQUIRED)
    set(STYLE_DEBUGGER_COMMON_QT_LIBRARIES
        CommonQt::Media
        CommonQt::Code
        CommonQt::UI
        CommonQt::Core)
    set(STYLE_DEBUGGER_DOTFILES_LIBRARIES "")
else()
    dotfiles_add_common_qt()
    dotfiles_add_dotfiles_qt()
    set(STYLE_DEBUGGER_COMMON_QT_LIBRARIES
        common-qt-media
        common-qt-code
        common-qt-ui
        common-qt-core)
    set(STYLE_DEBUGGER_DOTFILES_LIBRARIES dotfiles-qt)
endif()

set(SOURCES
    src/main.cpp
    src/mainwindow.h
    src/mainwindow.cpp
    src/widget_debug_dialog.h
    src/widget_debug_dialog.cpp
    src/widget_properties_dialog.h
    src/widget_properties_dialog.cpp
    src/theme_editor_window.h
    src/theme_editor_window.cpp
    src/delegates.h
    src/delegates.cpp
    src/tabs/standard_widgets_tab.h
    src/tabs/standard_widgets_tab.cpp
    src/tabs/views_delegates_tab.h
    src/tabs/views_delegates_tab.cpp
    src/tabs/common_components_tab.h
    src/tabs/common_components_tab.cpp
    src/tabs/dialogs_toasts_tab.h
    src/tabs/dialogs_toasts_tab.cpp
    src/tabs/theme_matrix_tab.h
    src/tabs/theme_matrix_tab.cpp
    src/tabs/ratings_meters_tab.h
    src/tabs/ratings_meters_tab.cpp
    src/tabs/editor_syntax_tab.h
    src/tabs/editor_syntax_tab.cpp
    src/tabs/component_matrix_tab.h
    src/tabs/component_matrix_tab.cpp
    src/components/component_catalog.h
    src/components/component_catalog.cpp
)

add_executable(style-debugger ${SOURCES})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(style-debugger PRIVATE resources.qrc)

if(COMMAND dotfiles_default_options)
    dotfiles_default_options(style-debugger)
    dotfiles_allow_sfinae_incomplete(style-debugger)
    dotfiles_optional_lto(style-debugger)
else()
    target_compile_features(style-debugger PRIVATE cxx_std_20)
endif()

target_include_directories(style-debugger PRIVATE src)

target_link_libraries(style-debugger PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    ${STYLE_DEBUGGER_COMMON_QT_LIBRARIES}
    ${STYLE_DEBUGGER_DOTFILES_LIBRARIES}
)
if(NOT STYLE_DEBUGGER_USE_INSTALLED_COMMONQT)
    target_compile_definitions(style-debugger PRIVATE
        STYLE_DEBUGGER_DOTFILES_BUILD)
    dotfiles_version_stamp(style-debugger RELEASE_COMPONENT style-debugger
        SCOPES style-debugger COMMON_QT_GROUPS core ui code media)
endif()

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

set(_style_debugger_default_snapshots "${CMAKE_CURRENT_SOURCE_DIR}/../snapshots")
set(_style_debugger_sandbox "${CMAKE_CURRENT_SOURCE_DIR}/../../test/process_sandbox_main.cpp")
set(_style_debugger_snapshot_default OFF)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt/test/process_sandbox_main.cpp")
    set(_style_debugger_default_snapshots "${CMAKE_CURRENT_SOURCE_DIR}/../tests/snapshots/style-debugger")
    set(_style_debugger_sandbox "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt/test/process_sandbox_main.cpp")
    set(_style_debugger_snapshot_default ON)
endif()
set(STYLE_DEBUGGER_SNAPSHOT_DIR "${_style_debugger_default_snapshots}" CACHE PATH
    "Reference PNGs for the gallery snapshot test")
set(_style_debugger_snapshot_font_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/snapshots/fonts")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt/tests/snapshots/fonts")
    set(_style_debugger_snapshot_font_dir
        "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt/tests/snapshots/fonts")
endif()
option(STYLE_DEBUGGER_SNAPSHOTS "Build the gallery snapshot test" ${_style_debugger_snapshot_default})

# dotfiles_add_qt_test() exists only in the monorepo superbuild. A standalone
# checkout (STYLE_DEBUGGER_USE_INSTALLED_COMMONQT=ON) still builds the same
# suites, against the installed CommonQt package.
function(style_debugger_add_qt_test name)
    cmake_parse_arguments(ARG "" "TIMEOUT" "SOURCES;INCLUDE_DIRS;LABELS" ${ARGN})
    if(COMMAND dotfiles_add_qt_test)
        if(ARG_TIMEOUT)
            dotfiles_add_qt_test(${name}
                SOURCES ${ARG_SOURCES}
                LIBRARIES ${STYLE_DEBUGGER_COMMON_QT_LIBRARIES}
                INCLUDE_DIRS ${ARG_INCLUDE_DIRS}
                LABELS "${ARG_LABELS}"
                TIMEOUT ${ARG_TIMEOUT})
        else()
            dotfiles_add_qt_test(${name}
                SOURCES ${ARG_SOURCES}
                LIBRARIES ${STYLE_DEBUGGER_COMMON_QT_LIBRARIES}
                INCLUDE_DIRS ${ARG_INCLUDE_DIRS}
                LABELS "${ARG_LABELS}")
        endif()
        return()
    endif()

    add_executable(${name} ${ARG_SOURCES} "${_style_debugger_sandbox}")
    target_include_directories(${name} PRIVATE ${ARG_INCLUDE_DIRS})
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_link_libraries(${name} PRIVATE Qt6::Test ${STYLE_DEBUGGER_COMMON_QT_LIBRARIES})
    add_test(NAME ${name} COMMAND $<TARGET_FILE:${name}>)
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS "${ARG_LABELS}")
    if(ARG_TIMEOUT)
        set_tests_properties(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
    endif()
endfunction()

if(BUILD_TESTING AND TARGET Qt6::Test)
    style_debugger_add_qt_test(style-debugger-widget-debug-dialog-test
        SOURCES
            tests/widget_debug_dialog_test.cpp
            src/widget_debug_dialog.cpp
            src/widget_properties_dialog.cpp
        INCLUDE_DIRS src
        LABELS "ui")

    if(STYLE_DEBUGGER_SNAPSHOTS)
        # Every tab at one full-size canvas, compared with the references the
        # PySide6 gallery is tested against (tests/snapshots/style-debugger).
        style_debugger_add_qt_test(style-debugger-gallery-snapshot-test
            SOURCES
                tests/gallery_snapshot_test.cpp
                src/tabs/standard_widgets_tab.cpp
                src/tabs/views_delegates_tab.cpp
                src/tabs/common_components_tab.cpp
                src/components/component_catalog.cpp
                src/tabs/component_matrix_tab.cpp
                src/tabs/dialogs_toasts_tab.cpp
                src/tabs/theme_matrix_tab.cpp
                src/tabs/ratings_meters_tab.cpp
                src/tabs/editor_syntax_tab.cpp
                src/delegates.cpp
            INCLUDE_DIRS src
            LABELS "ui"
            TIMEOUT 600)
        target_compile_definitions(style-debugger-gallery-snapshot-test PRIVATE
            "STYLE_DEBUGGER_SNAPSHOT_DIR=\"${STYLE_DEBUGGER_SNAPSHOT_DIR}\"")
        target_compile_definitions(style-debugger-gallery-snapshot-test PRIVATE
            "STYLE_DEBUGGER_SNAPSHOT_FONT_DIR=\"${_style_debugger_snapshot_font_dir}\"")
    endif()

    if(STYLE_DEBUGGER_SNAPSHOTS)
        # One control per image, at a published size: the references the QML and
        # Slint ports are compared with item by item (tests/snapshots/.../items).
        style_debugger_add_qt_test(style-debugger-component-items-snapshot-test
            SOURCES
                tests/component_items_snapshot_test.cpp
            INCLUDE_DIRS src
            LABELS "ui"
            TIMEOUT 300)
        target_compile_definitions(style-debugger-component-items-snapshot-test PRIVATE
            "STYLE_DEBUGGER_SNAPSHOT_DIR=\"${STYLE_DEBUGGER_SNAPSHOT_DIR}\"")
        target_compile_definitions(style-debugger-component-items-snapshot-test PRIVATE
            "STYLE_DEBUGGER_SNAPSHOT_FONT_DIR=\"${_style_debugger_snapshot_font_dir}\"")
    endif()

    style_debugger_add_qt_test(style-debugger-showcase-test
        SOURCES
            tests/showcase_test.cpp
            src/delegates.cpp
            src/tabs/dialogs_toasts_tab.cpp
            src/tabs/views_delegates_tab.cpp
        INCLUDE_DIRS src
        LABELS "ui")

    style_debugger_add_qt_test(style-debugger-theme-editor-test
        SOURCES
            tests/theme_editor_window_test.cpp
            src/theme_editor_window.cpp
        INCLUDE_DIRS src
        LABELS "ui")

    # Builds every catalog row offscreen and checks that no visual class in the
    # in-tree headers lacks a row (or an allowlist entry saying why).
    style_debugger_add_qt_test(style-debugger-component-matrix-test
        SOURCES
            tests/component_matrix_test.cpp
            src/components/component_catalog.cpp
            src/tabs/component_matrix_tab.cpp
        INCLUDE_DIRS src
        LABELS "ui")
    set(_style_debugger_commonqt_headers
        "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt/include/common-qt")
    if(IS_DIRECTORY "${_style_debugger_commonqt_headers}")
        target_compile_definitions(style-debugger-component-matrix-test PRIVATE
            "STYLE_DEBUGGER_COMMONQT_HEADER_DIR=\"${_style_debugger_commonqt_headers}\"")
    endif()
endif()

install(TARGETS style-debugger DESTINATION bin)
install(FILES style-debugger.desktop DESTINATION share/applications OPTIONAL)
install(FILES style-debugger.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)
