cmake_minimum_required(VERSION 3.21)
project(watchers_native_qml LANGUAGES CXX)

option(COMMONUI_QML_BUILD_SNAPSHOT_RENDERER
    "Build the native renderer used by QML snapshot checks" OFF)

# This project has its own CMake tree; share the per-user C++ compile lock with
# the apps superbuild and standalone CommonQt builds.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/CppCompileGuard.cmake")

# This project has its own top-level CMake configuration when built by its
# Makefile, so it takes the same budget-sized Ninja job pool as the superbuild.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/CompileJobPool.cmake")

set(DOTFILES_CXX_STANDARD 23 CACHE STRING
    "C++ standard for the native application tree (20, 23, or 26)")
set_property(CACHE DOTFILES_CXX_STANDARD PROPERTY STRINGS 20 23 26)
set(CMAKE_CXX_STANDARD "${DOTFILES_CXX_STANDARD}")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Qml Quick DBus Network Concurrent)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LUAJIT REQUIRED IMPORTED_TARGET luajit)
# NativeAudioMetadata wraps CommonQt's TagLib-backed reader/writer.
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
find_package(KF6SyntaxHighlighting REQUIRED)

# The utility bridge links only CommonQt's non-media UI/Core groups. Keep it a
# separate QML plugin so these shared helpers do not pull mpv or LuaJIT into
# processes which only need colors, paths, dates, text, or tree formatting.
# In SDK packaging builds, CommonQt is already the parent project; reuse those
# targets rather than configure and compile a duplicate set in another tree.
if(NOT TARGET common-qt-core)
    set(COMMON_QT_BUILD_MEDIA OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_STYLE_PLUGIN OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_PYTHON_BINDINGS OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_API_DOCS OFF CACHE BOOL "" FORCE)
    set(COMMON_QT_BUILD_SNAPSHOT_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt"
        "${CMAKE_CURRENT_BINARY_DIR}/common-qt" EXCLUDE_FROM_ALL)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
   CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
    add_compile_options(-Wlifetime-safety-permissive -Wlifetime-safety-validations)
endif()
if(DOTFILES_ENABLE_UNSAFE_BUFFER_WARNINGS AND
   CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
   CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16)
    add_compile_options(-Wunsafe-buffer-usage)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_definitions(
        $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:_GLIBCXX_ASSERTIONS>)
endif()

add_library(watchersnativeplugin MODULE
    plugin.cpp
    WatcherData.cpp
    WatcherData.h
    NativeClipboard.cpp
    NativeClipboard.h
    NativeSettings.cpp
    NativeSettings.h
    NativeShell.cpp
    NativeShell.h
    NativeWaveform.cpp
    NativeWaveform.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_peaks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_peaks.h"
    NativePreviewReader.cpp
    NativePreviewReader.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/browser_launcher.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_entry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_entry.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_launch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_launch.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code/async_video_frame_extractor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/async_video_frame_extractor.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/text_file_codec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/text_file_codec.h"
    NativeHighlighter.cpp
    NativeHighlighter.h
    NativeEntityListModel.cpp
    NativeEntityListModel.h
    NativeFileTreeModel.cpp
    NativeFileTreeModel.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/ui/file_tree_model.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_tree_model.h"
    NativeMprisService.cpp
    NativeMprisService.h
    NativeAssetCache.cpp
    NativeAssetCache.h
    NativeColorHistory.cpp
    NativeColorHistory.h
    NativeTextFileCodec.cpp
    NativeTextFileCodec.h
    NativeTextUtils.cpp
    NativeTextUtils.h
    NativeKeySequence.cpp
    NativeKeySequence.h
    NativeFileUtilities.cpp
    NativeFileUtilities.h
    NativeRestClient.cpp
    NativeRestClient.h
    NativeJsonStore.cpp
    NativeJsonStore.h
    NativeMediaUtilities.cpp
    NativeMediaUtilities.h
    NativeVideoFrameExtractor.cpp
    NativeVideoFrameExtractor.h
    NativeImageUtils.cpp
    NativeImageUtils.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_effects.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_effects.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_format_info.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_format_info.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/equalizer_presets.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/equalizer_presets.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_artwork.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_artwork.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/text_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/text_utils.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_scan.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_scan.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_backup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_backup.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/rest_client.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/rest_client.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/logging_network_access_manager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/logging_network_access_manager.h"
    NativeRecentValues.cpp
    NativeRecentValues.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/recent_values.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/recent_values.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/json_store.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/json_store.h"
    NativeChromiumBookmarks.cpp
    NativeChromiumBookmarks.h
    NativeGitRepository.cpp
    NativeGitRepository.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/chromium_bookmarks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/chromium_bookmarks.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/git_repository.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/git_repository.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/process_runner.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/process_runner.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_filename_parser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_filename_parser.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_cli_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_cli_utils.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_format_info.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_format_info.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_lua_logic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_lua_logic.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/resources/media_lua_logic.qrc"
    NativeAudioMetadata.cpp
    NativeAudioMetadata.h
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_metadata.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_metadata.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_metadata_io.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_metadata_io.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/image_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/image_utils.h"
)
target_include_directories(watchersnativeplugin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../include"
)
target_link_libraries(watchersnativeplugin PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::DBus Qt6::Network Qt6::Concurrent
    KF6::SyntaxHighlighting PkgConfig::LUAJIT PkgConfig::TAGLIB
)
target_compile_features(watchersnativeplugin PRIVATE cxx_std_20)
target_compile_options(watchersnativeplugin PRIVATE -Wall -Wextra -Wpedantic)

set(QML_MODULE_DIR "${CMAKE_BINARY_DIR}/Watchers/Native")
set_target_properties(watchersnativeplugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${QML_MODULE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${QML_MODULE_DIR}"
)
file(MAKE_DIRECTORY "${QML_MODULE_DIR}")
configure_file(qmldir "${QML_MODULE_DIR}/qmldir" COPYONLY)
configure_file(watchersnativeplugin.qmltypes "${QML_MODULE_DIR}/watchersnativeplugin.qmltypes" COPYONLY)

include(GNUInstallDirs)
install(TARGETS watchersnativeplugin
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/Watchers/Native"
    RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/Watchers/Native"
)
install(FILES qmldir watchersnativeplugin.qmltypes
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/Watchers/Native")

# Keep the theme bridge separate from Watchers.Native. Theme.qml is used by
# lightweight controls and plasmoids that should not acquire the media and
# syntax-highlighting dependencies of the full native service plugin.
add_library(commonui_theme_bridge MODULE
    theme_bridge_plugin.cpp
    NativeTheme.cpp
    NativeTheme.h
)
target_link_libraries(commonui_theme_bridge PRIVATE commonui-theme-core Qt6::Qml)
target_compile_features(commonui_theme_bridge PRIVATE cxx_std_20)
target_compile_options(commonui_theme_bridge PRIVATE -Wall -Wextra -Wpedantic)
set(THEME_BRIDGE_DIR "${CMAKE_BINARY_DIR}/CommonUi/ThemeBridge")
set_target_properties(commonui_theme_bridge PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${THEME_BRIDGE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${THEME_BRIDGE_DIR}"
)
file(MAKE_DIRECTORY "${THEME_BRIDGE_DIR}")
configure_file(theme_bridge_qmldir "${THEME_BRIDGE_DIR}/qmldir" COPYONLY)
install(TARGETS commonui_theme_bridge
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/ThemeBridge"
    RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/ThemeBridge")
install(FILES theme_bridge_qmldir
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/ThemeBridge"
    RENAME qmldir)

add_library(commonui_helpers MODULE
    helpers_plugin.cpp
    NativeCommonUiHelpers.cpp
    NativeCommonUiHelpers.h
)
target_link_libraries(commonui_helpers PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Qml
    common-qt-ui)
target_compile_features(commonui_helpers PRIVATE cxx_std_23)
target_compile_options(commonui_helpers PRIVATE -Wall -Wextra -Wpedantic)
set(HELPERS_DIR "${CMAKE_BINARY_DIR}/CommonUi/Helpers")
set_target_properties(commonui_helpers PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${HELPERS_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${HELPERS_DIR}"
)
file(MAKE_DIRECTORY "${HELPERS_DIR}")
configure_file(helpers_qmldir "${HELPERS_DIR}/qmldir" COPYONLY)
install(TARGETS commonui_helpers
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/Helpers"
    RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/Helpers")
install(FILES helpers_qmldir
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml/CommonUi/Helpers"
    RENAME qmldir)

include(CTest)
if(BUILD_TESTING OR COMMONUI_QML_BUILD_SNAPSHOT_RENDERER)
    add_executable(commonui_qml_snapshot_renderer
        tests/qml_snapshot_renderer.cpp
    )
    target_link_libraries(commonui_qml_snapshot_renderer PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick
    )
    target_compile_features(commonui_qml_snapshot_renderer PRIVATE cxx_std_20)
    target_compile_options(commonui_qml_snapshot_renderer PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(commonui_native_theme_test
        tests/tst_native_theme.cpp
        NativeTheme.cpp
        NativeTheme.h
    )
    target_include_directories(commonui_native_theme_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(commonui_native_theme_test PRIVATE commonui-theme-core Qt6::Test)
    target_compile_features(commonui_native_theme_test PRIVATE cxx_std_20)
    target_compile_options(commonui_native_theme_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_theme_test COMMAND commonui_native_theme_test)
    set_tests_properties(commonui_native_theme_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(watchers_native_test
        tests/tst_watcherdata.cpp
        WatcherData.cpp
        WatcherData.h
    )
    target_link_libraries(watchers_native_test PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::DBus Qt6::Test)
    target_compile_definitions(watchers_native_test PRIVATE
        COMMON_UI_QML_IMPORT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/.."
        WATCHERS_NATIVE_QML_IMPORT_PATH="${CMAKE_BINARY_DIR}"
    )
    target_compile_options(watchers_native_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME watchers_native_test COMMAND watchers_native_test)
    set_tests_properties(watchers_native_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_key_sequence_test
        tests/tst_native_key_sequence.cpp
        NativeKeySequence.cpp
        NativeKeySequence.h
    )
    target_link_libraries(commonui_native_key_sequence_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_options(commonui_native_key_sequence_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_key_sequence_test COMMAND commonui_native_key_sequence_test)
    set_tests_properties(commonui_native_key_sequence_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_audio_peaks_test
        tests/tst_audio_peaks.cpp
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_peaks.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_peaks.h"
    )
    target_include_directories(commonui_audio_peaks_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_audio_peaks_test PRIVATE Qt6::Core Qt6::Test)
    target_compile_options(commonui_audio_peaks_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_audio_peaks_test COMMAND commonui_audio_peaks_test)
    set_tests_properties(commonui_audio_peaks_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_bridge_test
        tests/tst_native_bridge.cpp
        NativeClipboard.cpp
        NativeClipboard.h
        NativeSettings.cpp
        NativeSettings.h
        NativeShell.cpp
        NativeShell.h
        NativeWaveform.cpp
        NativeWaveform.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_peaks.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_peaks.h"
        NativePreviewReader.cpp
        NativePreviewReader.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/browser_launcher.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_entry.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_entry.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_launch.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_launch.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_entry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_entry.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/desktop_launch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/desktop_launch.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code/async_video_frame_extractor.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/async_video_frame_extractor.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/text_file_codec.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/text_file_codec.h"
    )
    target_include_directories(commonui_native_bridge_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_bridge_test PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::DBus Qt6::Test)
    target_compile_definitions(commonui_native_bridge_test PRIVATE
        WATCHERS_NATIVE_QML_IMPORT_PATH="${CMAKE_BINARY_DIR}"
    )
    target_compile_options(commonui_native_bridge_test PRIVATE -Wall -Wextra -Wpedantic)
    add_dependencies(commonui_native_bridge_test watchersnativeplugin)
    add_test(NAME commonui_native_bridge_test COMMAND commonui_native_bridge_test)
    set_tests_properties(commonui_native_bridge_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_highlighter_test
        tests/tst_native_highlighter.cpp
    )
    target_include_directories(commonui_native_highlighter_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code"
    )
    target_link_libraries(commonui_native_highlighter_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test
        KF6::SyntaxHighlighting)
    target_compile_definitions(commonui_native_highlighter_test PRIVATE
        COMMON_UI_QML_IMPORT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/.."
        WATCHERS_NATIVE_QML_IMPORT_PATH="${CMAKE_BINARY_DIR}"
    )
    target_compile_options(commonui_native_highlighter_test PRIVATE -Wall -Wextra -Wpedantic)
    add_dependencies(commonui_native_highlighter_test watchersnativeplugin)
    add_test(NAME commonui_native_highlighter_test COMMAND commonui_native_highlighter_test)
    set_tests_properties(commonui_native_highlighter_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_color_history_test
        tests/tst_native_color_history.cpp
        NativeColorHistory.cpp
        NativeColorHistory.h
    )
    target_link_libraries(commonui_native_color_history_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_options(commonui_native_color_history_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_color_history_test COMMAND commonui_native_color_history_test)
    set_tests_properties(commonui_native_color_history_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_text_file_codec_test
        tests/tst_native_text_file_codec.cpp
        NativeTextFileCodec.cpp
        NativeTextFileCodec.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/text_file_codec.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/text_file_codec.h"
    )
    target_include_directories(commonui_native_text_file_codec_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_text_file_codec_test PRIVATE
        Qt6::Core Qt6::Test)
    target_compile_options(commonui_native_text_file_codec_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_text_file_codec_test
        COMMAND commonui_native_text_file_codec_test)
    set_tests_properties(commonui_native_text_file_codec_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_entity_list_model_test
        tests/tst_native_entity_list_model.cpp
        NativeEntityListModel.cpp
        NativeEntityListModel.h
    )
    target_link_libraries(commonui_native_entity_list_model_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
    target_compile_definitions(commonui_native_entity_list_model_test PRIVATE
        WATCHERS_NATIVE_QML_IMPORT_PATH="${CMAKE_BINARY_DIR}")
    target_compile_options(commonui_native_entity_list_model_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_dependencies(commonui_native_entity_list_model_test watchersnativeplugin)
    add_test(NAME commonui_native_entity_list_model_test
        COMMAND commonui_native_entity_list_model_test)
    set_tests_properties(commonui_native_entity_list_model_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_file_tree_model_test
        tests/tst_native_file_tree_model.cpp
        NativeFileTreeModel.cpp
        NativeFileTreeModel.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/ui/file_tree_model.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_tree_model.h"
    )
    target_include_directories(commonui_native_file_tree_model_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_file_tree_model_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Test)
    target_compile_options(commonui_native_file_tree_model_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_file_tree_model_test
        COMMAND commonui_native_file_tree_model_test)
    set_tests_properties(commonui_native_file_tree_model_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    find_program(DBUS_RUN_SESSION_EXECUTABLE dbus-run-session REQUIRED)
    add_executable(commonui_native_mpris_service_test
        tests/tst_native_mpris_service.cpp
        NativeMprisService.cpp
        NativeMprisService.h
    )
    target_link_libraries(commonui_native_mpris_service_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::DBus Qt6::Test)
    target_compile_options(commonui_native_mpris_service_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_mpris_service_test
        COMMAND "${DBUS_RUN_SESSION_EXECUTABLE}" --
            "$<TARGET_FILE:commonui_native_mpris_service_test>")
    set_tests_properties(commonui_native_mpris_service_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_asset_cache_test
        tests/tst_native_asset_cache.cpp
        NativeAssetCache.cpp
        NativeAssetCache.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code/async_video_frame_extractor.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/async_video_frame_extractor.h"
    )
    target_include_directories(commonui_native_asset_cache_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code"
    )
    target_link_libraries(commonui_native_asset_cache_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Network Qt6::Test)
    target_compile_options(commonui_native_asset_cache_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_asset_cache_test
        COMMAND commonui_native_asset_cache_test)
    set_tests_properties(commonui_native_asset_cache_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_audio_metadata_test
        tests/tst_native_audio_metadata.cpp
        NativeAudioMetadata.cpp
        NativeAudioMetadata.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_metadata.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_metadata.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_metadata_io.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_metadata_io.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/image_utils.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/image_utils.h"
    )
    target_include_directories(commonui_native_audio_metadata_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media"
    )
    target_link_libraries(commonui_native_audio_metadata_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Concurrent Qt6::Test PkgConfig::TAGLIB)
    target_compile_features(commonui_native_audio_metadata_test PRIVATE cxx_std_20)
    target_compile_options(commonui_native_audio_metadata_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_audio_metadata_test
        COMMAND commonui_native_audio_metadata_test)
    set_tests_properties(commonui_native_audio_metadata_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_qml_audio_parity_test
        tests/tst_qml_audio_parity.cpp
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_effects.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_effects.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_format_info.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_format_info.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/equalizer_presets.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/equalizer_presets.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/json_store.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/json_store.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/process_runner.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/process_runner.h"
    )
    target_include_directories(commonui_qml_audio_parity_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_qml_audio_parity_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
    target_compile_features(commonui_qml_audio_parity_test PRIVATE cxx_std_20)
    target_compile_definitions(commonui_qml_audio_parity_test PRIVATE
        COMMON_UI_QML_IMPORT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/.."
        WATCHERS_NATIVE_QML_IMPORT_PATH="${CMAKE_BINARY_DIR}"
    )
    target_compile_options(commonui_qml_audio_parity_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_dependencies(commonui_qml_audio_parity_test watchersnativeplugin)
    add_test(NAME commonui_qml_audio_parity_test
        COMMAND commonui_qml_audio_parity_test)
    set_tests_properties(commonui_qml_audio_parity_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_recent_values_test
        tests/tst_native_recent_values.cpp
        NativeRecentValues.cpp
        NativeRecentValues.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/recent_values.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/recent_values.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/json_store.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/json_store.h"
    )
    target_include_directories(commonui_native_recent_values_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../include"
    )
    target_link_libraries(commonui_native_recent_values_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_features(commonui_native_recent_values_test PRIVATE cxx_std_20)
    target_compile_options(commonui_native_recent_values_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_recent_values_test
        COMMAND commonui_native_recent_values_test)
    set_tests_properties(commonui_native_recent_values_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_repository_services_test
        tests/tst_native_repository_services.cpp
        NativeChromiumBookmarks.cpp
        NativeChromiumBookmarks.h
        NativeGitRepository.cpp
        NativeGitRepository.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/chromium_bookmarks.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/chromium_bookmarks.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/git_repository.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/git_repository.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/process_runner.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/process_runner.h"
    )
    target_include_directories(commonui_native_repository_services_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_repository_services_test PRIVATE
        Qt6::Core Qt6::Concurrent Qt6::Test)
    target_compile_options(commonui_native_repository_services_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_repository_services_test
        COMMAND commonui_native_repository_services_test)
    set_tests_properties(commonui_native_repository_services_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_text_utils_test
        tests/tst_native_text_utils.cpp
        NativeTextUtils.cpp
        NativeTextUtils.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/text_utils.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/text_utils.h"
    )
    target_include_directories(commonui_native_text_utils_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_text_utils_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_options(commonui_native_text_utils_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_text_utils_test
        COMMAND commonui_native_text_utils_test)
    set_tests_properties(commonui_native_text_utils_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_file_utilities_test
        tests/tst_native_file_utilities.cpp
        NativeFileUtilities.cpp
        NativeFileUtilities.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_scan.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_scan.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_backup.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_backup.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
    )
    target_include_directories(commonui_native_file_utilities_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_file_utilities_test PRIVATE
        Qt6::Core Qt6::Test)
    target_compile_options(commonui_native_file_utilities_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_file_utilities_test
        COMMAND commonui_native_file_utilities_test)
    set_tests_properties(commonui_native_file_utilities_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_rest_client_test
        tests/tst_native_rest_client.cpp
        NativeRestClient.cpp
        NativeRestClient.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/rest_client.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/rest_client.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/logging_network_access_manager.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/logging_network_access_manager.h"
    )
    target_include_directories(commonui_native_rest_client_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_rest_client_test PRIVATE
        Qt6::Core Qt6::Network Qt6::Test)
    target_compile_options(commonui_native_rest_client_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_rest_client_test
        COMMAND commonui_native_rest_client_test)
    set_tests_properties(commonui_native_rest_client_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_json_store_test
        tests/tst_native_json_store.cpp
        NativeJsonStore.cpp
        NativeJsonStore.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/json_store.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/json_store.h"
    )
    target_include_directories(commonui_native_json_store_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_json_store_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_features(commonui_native_json_store_test PRIVATE cxx_std_20)
    target_compile_options(commonui_native_json_store_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_json_store_test
        COMMAND commonui_native_json_store_test)
    set_tests_properties(commonui_native_json_store_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_video_frame_extractor_test
        tests/tst_native_video_frame_extractor.cpp
        NativeVideoFrameExtractor.cpp
        NativeVideoFrameExtractor.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/code/async_video_frame_extractor.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/async_video_frame_extractor.h"
    )
    target_include_directories(commonui_native_video_frame_extractor_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_video_frame_extractor_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_options(commonui_native_video_frame_extractor_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_video_frame_extractor_test
        COMMAND commonui_native_video_frame_extractor_test)
    set_tests_properties(commonui_native_video_frame_extractor_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_image_utils_test
        tests/tst_native_image_utils.cpp
        NativeImageUtils.cpp
        NativeImageUtils.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/image_utils.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/image_utils.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_artwork.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_artwork.h"
    )
    target_include_directories(commonui_native_image_utils_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
    )
    target_link_libraries(commonui_native_image_utils_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test)
    target_compile_options(commonui_native_image_utils_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_image_utils_test
        COMMAND commonui_native_image_utils_test)
    set_tests_properties(commonui_native_image_utils_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(commonui_native_media_utilities_test
        tests/tst_native_media_utilities.cpp
        NativeMediaUtilities.cpp
        NativeMediaUtilities.h
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_filename_parser.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_filename_parser.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_cli_utils.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/media_cli_utils.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_format_info.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_format_info.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/audio_effects.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/audio_effects.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/equalizer_presets.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/equalizer_presets.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_lua_logic.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media/media_lua_logic.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/resources/media_lua_logic.qrc"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/file_lock.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/file_lock.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/json_store.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/json_store.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/core/process_runner.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include/common-qt/process_runner.h"
    )
    target_include_directories(commonui_native_media_utilities_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../common-qt/src/media"
    )
    target_link_libraries(commonui_native_media_utilities_test PRIVATE
        Qt6::Core Qt6::Gui Qt6::Test PkgConfig::LUAJIT)
    target_compile_features(commonui_native_media_utilities_test PRIVATE cxx_std_20)
    target_compile_options(commonui_native_media_utilities_test PRIVATE
        -Wall -Wextra -Wpedantic)
    add_test(NAME commonui_native_media_utilities_test
        COMMAND commonui_native_media_utilities_test)
    set_tests_properties(commonui_native_media_utilities_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
