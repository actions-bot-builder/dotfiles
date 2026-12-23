cmake_minimum_required(VERSION 3.20)
project(cliphist-gui LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6SyntaxHighlighting CONFIG REQUIRED)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()
dotfiles_load_app_sources(cliphist-gui CLIPHIST_GUI)

add_library(cliphist-gui-core STATIC ${CLIPHIST_GUI_CORE_SOURCES})
target_include_directories(cliphist-gui-core PUBLIC src)
target_link_libraries(cliphist-gui-core PUBLIC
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
dotfiles_default_options(cliphist-gui-core)
dotfiles_allow_sfinae_incomplete(cliphist-gui-core)

add_executable(cliphist-gui ${CLIPHIST_GUI_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(cliphist-gui PRIVATE resources.qrc)
dotfiles_version_stamp(cliphist-gui RELEASE_COMPONENT cliphist-gui SCOPES cliphist-gui
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(cliphist-gui)
dotfiles_allow_sfinae_incomplete(cliphist-gui)
dotfiles_optional_lto(cliphist-gui)
target_link_libraries(cliphist-gui PRIVATE cliphist-gui-core)

install(TARGETS cliphist-gui DESTINATION bin)
install(FILES cliphist-gui.desktop DESTINATION share/applications OPTIONAL)
install(FILES cliphist-gui.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    add_executable(cliphist-gui-text-utils-tests
        tests/clip_text_utils_test.cpp
        src/clip_text_utils.cpp
        src/clip_text_utils.h
        src/clipentry.h
    )
    target_include_directories(cliphist-gui-text-utils-tests PRIVATE src)
    target_link_libraries(cliphist-gui-text-utils-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Test
    )
    dotfiles_default_options(cliphist-gui-text-utils-tests)
    dotfiles_add_test(cliphist-gui-text-utils cliphist-gui-text-utils-tests)
    dotfiles_test_build_target(cliphist-gui-text-utils cliphist-gui-text-utils-tests)

    # The model test uses its own member set instead of a browser, so it links
    # only the model sources and does not need Network.
    add_executable(cliphist-gui-tests
        tests/cliplistmodel_test.cpp
        src/clip_thumbnail_provider.h
        src/clipentry.h
        src/cliplistmodel.cpp
        src/cliplistmodel.h
    )
    target_include_directories(cliphist-gui-tests PRIVATE src)
    target_link_libraries(cliphist-gui-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
        KF6::SyntaxHighlighting
        common-qt
    )
    dotfiles_default_options(cliphist-gui-tests)
    dotfiles_allow_sfinae_incomplete(cliphist-gui-tests)
    dotfiles_add_test(cliphist-gui-model cliphist-gui-tests)
    dotfiles_test_build_target(cliphist-gui-model cliphist-gui-tests)

    foreach(suite shortcuts pin actions)
        add_executable(cliphist-gui-${suite}-tests tests/${suite}_test.cpp)
        target_link_libraries(cliphist-gui-${suite}-tests PRIVATE
            cliphist-gui-core
            Qt6::Test
        )
        dotfiles_default_options(cliphist-gui-${suite}-tests)
        dotfiles_allow_sfinae_incomplete(cliphist-gui-${suite}-tests)
        dotfiles_add_test(cliphist-gui-${suite} cliphist-gui-${suite}-tests)
        dotfiles_test_build_target(cliphist-gui-${suite} cliphist-gui-${suite}-tests)
    endforeach()

    set_tests_properties(cliphist-gui-shortcuts cliphist-gui-pin cliphist-gui-actions
        PROPERTIES
        # These suites exercise the clipboard helper, but route notifications
        # through the no-op notify-send mock instead of the user's session bus.
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;COMMON_UI_FORCE_CLIPBOARD_HELPER=1;COMMON_UI_FORCE_NOTIFICATION_HELPER=1;PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/mock-bin:$ENV{PATH}"
    )
endif()
