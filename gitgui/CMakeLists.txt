cmake_minimum_required(VERSION 3.20)
project(gitgui LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6SyntaxHighlighting CONFIG REQUIRED)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()
dotfiles_load_app_sources(gitgui GITGUI)

set(GITGUI_QUERY_SOURCES
    src/gitquery.cpp
    src/gitquery.h
    src/gitquerydiffs.cpp
)
list(REMOVE_ITEM GITGUI_CORE_SOURCES ${GITGUI_QUERY_SOURCES})

add_library(gitgui-query-core STATIC ${GITGUI_QUERY_SOURCES})
target_include_directories(gitgui-query-core PUBLIC src)
target_link_libraries(gitgui-query-core PUBLIC
    Qt6::Core
    common-qt-core
)
dotfiles_default_options(gitgui-query-core)

add_library(gitgui-core STATIC ${GITGUI_CORE_SOURCES})
target_include_directories(gitgui-core PUBLIC src)
target_link_libraries(gitgui-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    KF6::SyntaxHighlighting
    common-qt-code
    common-qt-ui
    common-qt-core
    dotfiles-qt
    gitgui-query-core
)
dotfiles_default_options(gitgui-core)

add_executable(gitgui ${GITGUI_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(gitgui PRIVATE resources.qrc)
dotfiles_version_stamp(gitgui RELEASE_COMPONENT gitgui SCOPES gitgui
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(gitgui)
dotfiles_optional_lto(gitgui)
target_link_libraries(gitgui PRIVATE gitgui-core)

install(TARGETS gitgui DESTINATION bin)
# The desktop entry names the icon by theme name, so it has to exist in the same
# hicolor tree.
install(FILES gitgui.desktop DESTINATION share/applications OPTIONAL)
install(FILES gitgui.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(gitgui-query-tests tests/gitquery_test.cpp)
    target_link_libraries(gitgui-query-tests PRIVATE gitgui-query-core Qt6::Test)
    dotfiles_default_options(gitgui-query-tests)
    dotfiles_add_test(gitgui-query-tests gitgui-query-tests)
    dotfiles_test_build_target(gitgui-query-tests gitgui-query-tests)

    add_executable(gitgui-tests tests/gitgui_test.cpp)
    target_link_libraries(gitgui-tests PRIVATE gitgui-core Qt6::Test)
    dotfiles_default_options(gitgui-tests)
    dotfiles_add_test(gitgui-tests gitgui-tests)
    dotfiles_test_build_target(gitgui-tests gitgui-tests)
    set_tests_properties(gitgui-tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(gitgui-snapshot-tests tests/snapshot_test.cpp)
    target_link_libraries(gitgui-snapshot-tests PRIVATE gitgui-core Qt6::Test)
    dotfiles_default_options(gitgui-snapshot-tests)
    dotfiles_add_test(gitgui-snapshot-tests gitgui-snapshot-tests)
    dotfiles_test_build_target(gitgui-snapshot-tests gitgui-snapshot-tests)
    set_tests_properties(gitgui-snapshot-tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
endif()
