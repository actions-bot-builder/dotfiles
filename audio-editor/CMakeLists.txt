cmake_minimum_required(VERSION 3.20)
project(audioeditor LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Multimedia Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(RUBBERBAND REQUIRED rubberband)
pkg_check_modules(LIBZIP REQUIRED libzip)

dotfiles_add_common_qt(MEDIA)
dotfiles_add_common_core()
dotfiles_add_dotfiles_qt()
if(NOT TARGET common-qt-media-tags)
    message(FATAL_ERROR "Audio Editor requires common-qt's TagLib-backed MediaTags target")
endif()

set(AUDIOEDITOR_CORE_SOURCES
    src/debuglog.cpp
    src/debuglog.h
    src/audio/audio_clip.h
    src/audio/audio_decoder.cpp
    src/audio/audio_decoder.h
    src/audio/audio_exporter.cpp
    src/audio/audio_exporter.h
    src/audio/audio_repair.cpp
    src/audio/audio_repair.h
    src/audio/audio_source.cpp
    src/audio/audio_source.h
    src/audio/audio_stretcher.cpp
    src/audio/audio_stretcher.h
    src/audio/clip_playback_engine.cpp
    src/audio/clip_playback_engine.h
    src/audio/clip_timeline.cpp
    src/audio/clip_timeline.h
    src/audio/tag_metadata.cpp
    src/audio/tag_metadata.h
    src/audio/track_eq_filter.cpp
    src/audio/track_eq_filter.h
    src/audio/timeline_command.cpp
    src/audio/timeline_command.h
    src/audio/timeline_state.h
    src/project/project_archive.cpp
    src/project/project_archive.h
    src/project/project_file.cpp
    src/project/project_file.h
    src/project/session_store.cpp
    src/project/session_store.h
    src/ui/amplify_silence_dialog.cpp
    src/ui/amplify_silence_dialog.h
    src/ui/clip_inspector_bar.cpp
    src/ui/clip_inspector_bar.h
    src/ui/clip_timeline_widget.cpp
    src/ui/clip_timeline_widget.h
    src/ui/config.cpp
    src/ui/config.h
    src/ui/mainwindow.cpp
    src/ui/mainwindow.h
    src/ui/remove_clipping_dialog.cpp
    src/ui/remove_clipping_dialog.h
    src/ui/remove_silence_dialog.cpp
    src/ui/remove_silence_dialog.h
    src/ui/session_recovery_dialog.cpp
    src/ui/session_recovery_dialog.h
    src/ui/settings_dialog.cpp
    src/ui/settings_dialog.h
    src/ui/track_selection_helpers.cpp
    src/ui/track_selection_helpers.h
)

add_library(audioeditor-core STATIC ${AUDIOEDITOR_CORE_SOURCES})
target_include_directories(audioeditor-core PUBLIC
    src
    src/audio
    src/ui
    ${RUBBERBAND_INCLUDE_DIRS}
    ${LIBZIP_INCLUDE_DIRS}
)
target_link_libraries(audioeditor-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Multimedia
    common-qt-media
    common-qt-media-tags
    common-qt-ui
    common-qt-core
    CommonCore::Core
    dotfiles-qt
    ${RUBBERBAND_LIBRARIES}
    ${LIBZIP_LIBRARIES}
)
dotfiles_default_options(audioeditor-core)
dotfiles_release_optimization(audioeditor-core -O2)

add_executable(audioeditor src/main.cpp resources.qrc)
dotfiles_version_stamp(audioeditor RELEASE_COMPONENT audio-editor SCOPES audio-editor
    COMMON_QT_GROUPS core ui media
    COMMON_CORE_GROUPS core)
dotfiles_default_options(audioeditor)
dotfiles_release_optimization(audioeditor -O2)
dotfiles_optional_lto(audioeditor)

target_link_libraries(audioeditor PRIVATE audioeditor-core)

install(TARGETS audioeditor DESTINATION bin)
install(FILES audioeditor.desktop DESTINATION share/applications OPTIONAL)
install(FILES audioeditor.svg DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)
install(FILES audioeditor-mue.xml DESTINATION share/mime/packages OPTIONAL)

if(BUILD_TESTING)
    macro(add_audioeditor_test target_name source_file label)
        add_executable(${target_name} ${source_file} resources.qrc)
        dotfiles_default_options(${target_name})
        target_link_libraries(${target_name} PRIVATE audioeditor-core common-qt-test-utils Qt6::Test)
        dotfiles_add_test(${target_name} ${target_name})
        dotfiles_test_build_target(${target_name} ${target_name})
        set_tests_properties(${target_name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        set_tests_properties(${target_name} PROPERTIES TIMEOUT 300 LABELS "${label}")
    endmacro()

    add_audioeditor_test(audioeditor-timeline-test tests/timeline_test.cpp audio)
    add_audioeditor_test(audioeditor-io-test tests/audio_io_test.cpp audio)
    add_audioeditor_test(audioeditor-project-test tests/project_session_test.cpp project)
    add_audioeditor_test(audioeditor-ui-test tests/editor_ui_test.cpp ui)
endif()
