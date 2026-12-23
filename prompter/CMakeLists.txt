cmake_minimum_required(VERSION 3.20)
project(prompter LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()
dotfiles_load_app_sources(prompter PROMPTER)

add_library(prompter-core STATIC ${PROMPTER_CORE_SOURCES})
target_include_directories(prompter-core PUBLIC src)
target_compile_definitions(prompter-core PUBLIC
    PROMPTER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prompter-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    common-qt-code
    common-qt-ui
    common-qt-core
    dotfiles-qt
)
dotfiles_default_options(prompter-core)

add_executable(prompter ${PROMPTER_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(prompter PRIVATE resources.qrc)
dotfiles_version_stamp(prompter RELEASE_COMPONENT prompter SCOPES prompter
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(prompter)
dotfiles_optional_lto(prompter)
target_link_libraries(prompter PRIVATE prompter-core)

install(TARGETS prompter DESTINATION bin)
install(FILES llm-prompter.desktop DESTINATION share/applications OPTIONAL)
install(FILES ai.svg
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)
install(FILES aistudio_schema.json DESTINATION share/prompter)

if(BUILD_TESTING)
    add_executable(prompter-tests tests/prompter_test.cpp)
    target_link_libraries(prompter-tests PRIVATE prompter-core Qt6::Test)
    dotfiles_default_options(prompter-tests)
    dotfiles_add_test(prompter-tests prompter-tests)
    dotfiles_test_build_target(prompter-tests prompter-tests)
    set_tests_properties(prompter-tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
endif()
