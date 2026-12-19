cmake_minimum_required(VERSION 3.20)
project(common-qt-package-smoke LANGUAGES CXX)

set(COMMON_QT_PACKAGE_PREFIX "" CACHE PATH "Staged common-qt install prefix")
if(NOT COMMON_QT_PACKAGE_PREFIX)
    message(FATAL_ERROR "Pass -DCOMMON_QT_PACKAGE_PREFIX=<staged install prefix>")
endif()

find_package(CommonQt CONFIG REQUIRED COMPONENTS Core UI Code Media PreviewAudio)

add_executable(commonqt-package-smoke main.cpp)
target_link_libraries(commonqt-package-smoke PRIVATE
    CommonQt::CommonQt CommonQt::Media CommonQt::PreviewAudio)

if(TARGET CommonQt::MediaTags)
    add_executable(commonqt-media-tags-smoke media_tags_main.cpp)
    target_link_libraries(commonqt-media-tags-smoke PRIVATE CommonQt::MediaTags)
endif()

enable_testing()
add_test(NAME commonqt-package-smoke COMMAND commonqt-package-smoke)
if(TARGET CommonQt::MediaTags)
    add_test(NAME commonqt-media-tags-smoke COMMAND commonqt-media-tags-smoke)
endif()
set_tests_properties(commonqt-package-smoke PROPERTIES
    ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=${COMMON_QT_PACKAGE_PREFIX}/lib/qt6/plugins")

add_custom_target(commonqt-package-smoke-run
    COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${CMAKE_CURRENT_BINARY_DIR}" --output-on-failure --no-tests=error
        -R "^commonqt-.*-smoke$"
    DEPENDS commonqt-package-smoke
    VERBATIM)
if(TARGET commonqt-media-tags-smoke)
    add_dependencies(commonqt-package-smoke-run commonqt-media-tags-smoke)
endif()
