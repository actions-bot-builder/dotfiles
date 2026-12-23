cmake_minimum_required(VERSION 3.20)
project(zettelkasten LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6SyntaxHighlighting CONFIG REQUIRED)

dotfiles_add_common_qt()
dotfiles_load_app_sources(zettelkasten-app ZETTELKASTEN)

add_library(zettelkasten-core STATIC ${ZETTELKASTEN_CORE_SOURCES})
target_include_directories(zettelkasten-core PUBLIC src)
target_link_libraries(zettelkasten-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    KF6::SyntaxHighlighting
    common-qt-code
    common-qt-ui
    common-qt-core
    dotfiles-qt
)
dotfiles_default_options(zettelkasten-core)
dotfiles_allow_sfinae_incomplete(zettelkasten-core)

add_executable(zettelkasten ${ZETTELKASTEN_MAIN})
dotfiles_version_stamp(zettelkasten RELEASE_COMPONENT zettelkasten-app SCOPES zettelkasten-app
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(zettelkasten)
dotfiles_allow_sfinae_incomplete(zettelkasten)
dotfiles_optional_lto(zettelkasten)
target_link_libraries(zettelkasten PRIVATE zettelkasten-core)

install(TARGETS zettelkasten DESTINATION bin)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(zettelkasten-tests tests/git_workflow_test.cpp)
    target_link_libraries(zettelkasten-tests PRIVATE zettelkasten-core Qt6::Test)
    dotfiles_default_options(zettelkasten-tests)
    dotfiles_allow_sfinae_incomplete(zettelkasten-tests)
    dotfiles_add_test(zettelkasten-git-workflow zettelkasten-tests)
    dotfiles_test_build_target(zettelkasten-git-workflow zettelkasten-tests)
    set_tests_properties(zettelkasten-git-workflow PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ZETTELKASTEN_DISABLE_STARTUP_PULL=1;PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/mock-bin:$ENV{PATH}"
    )
endif()
