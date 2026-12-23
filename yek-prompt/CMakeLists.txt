cmake_minimum_required(VERSION 3.20)
project(yek-prompt LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()

set(SOURCES
    src/main.cpp
    src/mainwindow.h
    src/mainwindow.cpp
    src/mainwindowpresets.cpp
    src/model.h
    src/model.cpp
    src/config.h
    src/config.cpp
    src/token_count.h
)

add_executable(yek-prompt ${SOURCES})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(yek-prompt PRIVATE resources.qrc)
dotfiles_version_stamp(yek-prompt RELEASE_COMPONENT yek-prompt SCOPES yek-prompt
    COMMON_QT_GROUPS core ui)

target_include_directories(yek-prompt PRIVATE src)
dotfiles_default_options(yek-prompt)
dotfiles_allow_sfinae_incomplete(yek-prompt)
dotfiles_optional_lto(yek-prompt)

target_link_libraries(yek-prompt PRIVATE
    common-qt-ui
    common-qt-core
    dotfiles-qt
)

install(TARGETS yek-prompt DESTINATION bin)
install(FILES yek-prompt.desktop DESTINATION share/applications OPTIONAL)
install(FILES yek-prompt.svg DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_program(YEK_PROMPT_READELF readelf REQUIRED)
        add_test(NAME yek-prompt-runtime-dependencies
            COMMAND ${CMAKE_COMMAND}
                -DREADELF=${YEK_PROMPT_READELF}
                -DAPP=$<TARGET_FILE:yek-prompt>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_runtime_dependencies.cmake)
        add_custom_target(yek-prompt-runtime-dependencies-test-build DEPENDS yek-prompt)
    endif()

    add_executable(yek-prompt-tests
        tests/yek_prompt_test.cpp
        src/model.h
        src/model.cpp
        src/config.h
        src/config.cpp
        src/token_count.h
    )

    target_include_directories(yek-prompt-tests PRIVATE src)
    target_link_libraries(yek-prompt-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
        common-qt
    )
    dotfiles_default_options(yek-prompt-tests)
    dotfiles_allow_sfinae_incomplete(yek-prompt-tests)
    dotfiles_add_test(yek-prompt-test yek-prompt-tests)
    dotfiles_test_build_target(yek-prompt-test yek-prompt-tests)
endif()
