cmake_minimum_required(VERSION 3.20)
project(kanata-viewer LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()

set(SOURCES
    src/main.cpp
    src/mainwindow.h
    src/mainwindow.cpp
    src/models.h
    src/parser.h
    src/parser.cpp
    src/layoutdef.h
    src/layoutdef.cpp
    src/keycapwidget.h
    src/keycapwidget.cpp
    src/keyboardview.h
    src/keyboardview.cpp
    src/inspectorwidget.h
    src/inspectorwidget.cpp
    src/styles.h
)

add_executable(kanata-viewer ${SOURCES})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(kanata-viewer PRIVATE resources.qrc)
dotfiles_version_stamp(kanata-viewer RELEASE_COMPONENT kanata-viewer
    SCOPES kanata-viewer COMMON_QT_GROUPS core ui)
dotfiles_default_options(kanata-viewer)
dotfiles_optional_lto(kanata-viewer)
target_include_directories(kanata-viewer PRIVATE src)
target_link_libraries(kanata-viewer PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    common-qt-ui
    common-qt-core
    dotfiles-qt
)

install(TARGETS kanata-viewer DESTINATION bin)
install(FILES kanata-viewer.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(kanata-viewer-tests
        tests/kanata_viewer_test.cpp
        src/models.h
        src/parser.h
        src/parser.cpp
        src/layoutdef.h
        src/layoutdef.cpp
    )
    target_include_directories(kanata-viewer-tests PRIVATE src)
    # layoutdef.cpp reads its badge colours from the shared theme, so the
    # logic-only test binary links common-qt too.
    target_link_libraries(kanata-viewer-tests PRIVATE Qt6::Core Qt6::Gui Qt6::Test common-qt)
    dotfiles_default_options(kanata-viewer-tests)
    dotfiles_add_test(kanata-viewer-tests kanata-viewer-tests)
    dotfiles_test_build_target(kanata-viewer-tests kanata-viewer-tests)

    add_executable(kanata-viewer-window-tests
        tests/mainwindow_test.cpp
        src/mainwindow.h
        src/mainwindow.cpp
        src/models.h
        src/parser.h
        src/parser.cpp
        src/layoutdef.h
        src/layoutdef.cpp
        src/keycapwidget.h
        src/keycapwidget.cpp
        src/keyboardview.h
        src/keyboardview.cpp
        src/inspectorwidget.h
        src/inspectorwidget.cpp
        src/styles.h
    )
    target_include_directories(kanata-viewer-window-tests PRIVATE src)
    target_link_libraries(kanata-viewer-window-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
        Qt6::Test
        common-qt
        dotfiles-qt
    )
    dotfiles_default_options(kanata-viewer-window-tests)
    dotfiles_add_test(kanata-viewer-window kanata-viewer-window-tests)
    dotfiles_test_build_target(kanata-viewer-window kanata-viewer-window-tests)
    set_tests_properties(kanata-viewer-window PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
