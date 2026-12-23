cmake_minimum_required(VERSION 3.20)
project(dotfiles-qt LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
include(ProjectDefaults)
include(Testing)
include(CompilerOptions)

include(cmake/sources.cmake)

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

add_library(dotfiles-qt STATIC
    ${DOTFILES_QT_CORE_SOURCES}
    ${DOTFILES_QT_HEADERS}
)
target_include_directories(dotfiles-qt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(dotfiles-qt PUBLIC common-qt-core common-qt-ui)
set_target_properties(dotfiles-qt PROPERTIES POSITION_INDEPENDENT_CODE ON)
dotfiles_default_options(dotfiles-qt)
dotfiles_optional_lto(dotfiles-qt)

if(BUILD_TESTING)
    foreach(suite IN LISTS DOTFILES_QT_TEST_SUITES)
        get_filename_component(suite_name "${suite}" NAME_WE)
        string(REPLACE "_" "-" suite_name "${suite_name}")
        dotfiles_add_qt_test(dotfiles-qt-${suite_name}
            SOURCES tests/${suite}
            LIBRARIES dotfiles-qt common-qt-test-utils
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()

    add_custom_target(dotfiles-qt-tests DEPENDS
        dotfiles-qt-app-updater-test
        dotfiles-qt-contract-revision-test
        dotfiles-qt-update-checker-test)
endif()
