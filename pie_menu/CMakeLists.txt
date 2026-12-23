cmake_minimum_required(VERSION 3.20)
project(pie_menu LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets DBus Network Multimedia Test)

dotfiles_add_common_qt()
dotfiles_load_app_sources(pie_menu PIE_MENU)

add_library(pie_menu-core STATIC ${PIE_MENU_CORE_SOURCES})
target_include_directories(pie_menu-core PUBLIC src)
target_link_libraries(pie_menu-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::DBus
    Qt6::Network
    Qt6::Multimedia
    common-qt-code
    common-qt-ui
    common-qt-core
)
dotfiles_default_options(pie_menu-core)

add_executable(pie_menu ${PIE_MENU_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(pie_menu PRIVATE resources.qrc)
dotfiles_version_stamp(pie_menu SCOPES pie_menu
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(pie_menu)
dotfiles_release_optimization(pie_menu -O2)
dotfiles_optional_lto(pie_menu)
target_link_libraries(pie_menu PRIVATE pie_menu-core)

install(TARGETS pie_menu DESTINATION bin)
install(FILES pie-menu.png
    DESTINATION share/icons/hicolor/scalable/apps RENAME pie-menu.png OPTIONAL)
# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(pie_menu-tests tests/config_test.cpp)
    target_link_libraries(pie_menu-tests PRIVATE pie_menu-core Qt6::Test)
    dotfiles_default_options(pie_menu-tests)
    dotfiles_add_test(pie_menu-tests pie_menu-tests)
    dotfiles_test_build_target(pie_menu-tests pie_menu-tests)
    set_tests_properties(pie_menu-tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(TARGET common-qt-media)
        dotfiles_add_qt_test(pie_menu-media-tests
            SOURCES tests/media_menu_test.cpp
            LIBRARIES pie_menu-core common-qt-media
            TIMEOUT 180
        )
    endif()
endif()
