cmake_minimum_required(VERSION 3.20)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" MUSICPLAYER_VERSION LIMIT_COUNT 1)
project(musicplayer VERSION "${MUSICPLAYER_VERSION}" LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/QtApp.cmake")
    set(MUSICPLAYER_DOTFILES_BUILD ON)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
    include(ProjectDefaults)
    include(Testing)
    include(QtApp)
    dotfiles_add_common_qt(MEDIA)
    set(MUSICPLAYER_COMMON_QT common-qt-media common-qt-ui common-qt-core)
    if(TARGET common-qt-media-tags)
        list(APPEND MUSICPLAYER_COMMON_QT common-qt-media-tags)
    else()
        message(FATAL_ERROR "Music Player requires common-qt's TagLib-backed MediaTags target")
    endif()
else()
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    find_package(CommonQt CONFIG REQUIRED COMPONENTS Core UI Media MediaTags)
    set(MUSICPLAYER_COMMON_QT CommonQt::Media CommonQt::UI CommonQt::Core)
    if(TARGET CommonQt::MediaTags)
        list(APPEND MUSICPLAYER_COMMON_QT CommonQt::MediaTags)
    else()
        message(FATAL_ERROR "Music Player requires the CommonQt::MediaTags package target")
    endif()
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent DBus Network)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()

include(cmake/sources.cmake)

configure_file(scripts/spotify_bridge.py spotify_bridge.py COPYONLY)

set(MUSICPLAYER_INCLUDE_DIRS
    src
    src/audio
    src/metadata
    src/playlist
    src/models
    src/scrobbler
    src/ui
)

# One compiled copy of the app's code, linked by the executable and by every
# test target. The suites used to build a second musicplayer-test-core with the
# same translation units.
add_library(musicplayer-core STATIC ${MUSICPLAYER_CORE_SOURCES})
target_sources(musicplayer-core PRIVATE playlist_icons.qrc)
target_include_directories(musicplayer-core PUBLIC ${MUSICPLAYER_INCLUDE_DIRS})
target_link_libraries(musicplayer-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::DBus
    Qt6::Network
    ${MUSICPLAYER_COMMON_QT}
)
target_compile_features(musicplayer-core PUBLIC cxx_std_20)

add_executable(musicplayer ${MUSICPLAYER_MAIN} resources.qrc)
configure_file(cmake/version.h.in generated/musicplayer_version.h @ONLY)
target_include_directories(musicplayer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(musicplayer PRIVATE musicplayer-core)

if(MUSICPLAYER_DOTFILES_BUILD)
    target_compile_definitions(musicplayer-core PUBLIC MUSICPLAYER_DOTFILES_BUILD)
    target_link_libraries(musicplayer-core PRIVATE dotfiles-qt)
    dotfiles_default_options(musicplayer-core)
    dotfiles_release_optimization(musicplayer-core -O2)
    dotfiles_version_stamp(musicplayer RELEASE_COMPONENT musicplayer
        SCOPES musicplayer COMMON_QT_GROUPS core ui media)
    dotfiles_default_options(musicplayer)
    dotfiles_release_optimization(musicplayer -O2)
    dotfiles_optional_lto(musicplayer)
endif()

install(TARGETS musicplayer RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES musicplayer.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES musicplayer.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
install(FILES scripts/spotify_bridge.py DESTINATION "${CMAKE_INSTALL_DATADIR}/musicplayer")
install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")

if(BUILD_TESTING)
    add_library(musicplayer-test-support STATIC
        tests/support/mock_http_server.cpp tests/support/mock_http_server.h)
    target_include_directories(musicplayer-test-support PUBLIC tests/support)
    target_link_libraries(musicplayer-test-support PUBLIC Qt6::Network)
    target_compile_features(musicplayer-test-support PUBLIC cxx_std_20)

    function(add_musicplayer_test target_name source_file label)
        add_executable(${target_name} ${source_file})
        target_link_libraries(${target_name} PRIVATE musicplayer-core musicplayer-test-support Qt6::Test)
        if(MUSICPLAYER_DOTFILES_BUILD)
            dotfiles_default_options(${target_name})
            dotfiles_add_test(${target_name} ${target_name})
            dotfiles_test_build_target(${target_name} ${target_name})
        else()
            target_sources(${target_name} PRIVATE tests/support/process_sandbox_main.cpp)
            add_test(NAME ${target_name} COMMAND ${target_name})
            add_custom_target(${target_name}-test-build DEPENDS ${target_name})
        endif()
        set_tests_properties(${target_name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;OMKAR_CLOUD_API_KEY=;SPOTIFY_COOKIE="
            TIMEOUT 300
            LABELS "${label}")
    endfunction()

    add_musicplayer_test(musicplayer-audio-test tests/audio_test.cpp audio)
    add_musicplayer_test(musicplayer-tag-test tests/tag_test.cpp tags)
    add_musicplayer_test(musicplayer-xspf-m3u-test tests/xspf_m3u_test.cpp playlists)
    add_musicplayer_test(musicplayer-playlist-path-fuzz-test tests/playlist_path_fuzz_test.cpp playlists)
    add_musicplayer_test(musicplayer-play-history-test tests/play_history_test.cpp models)
    add_musicplayer_test(musicplayer-filter-test tests/filter_test.cpp models)
    add_musicplayer_test(musicplayer-playlist-test tests/playlist_manager_test.cpp playlists)
    add_musicplayer_test(musicplayer-track-view-test tests/track_view_test.cpp models)
    add_musicplayer_test(musicplayer-cover-thumb-test tests/cover_thumb_test.cpp ui)
    add_musicplayer_test(musicplayer-wave-seek-bar-test tests/wave_seek_bar_test.cpp ui)
    add_musicplayer_test(musicplayer-play-queue-test tests/play_queue_test.cpp ui)
    # The session-recovery test kills a real process, so it needs the app itself.
    # $<TARGET_FILE:...> in a compile definition is only a path, not a build
    # dependency, so a selective `make test-musicplayer-play-queue-test` would
    # otherwise run against a missing or stale binary.
    target_compile_definitions(musicplayer-play-queue-test PRIVATE
        MUSICPLAYER_BINARY="$<TARGET_FILE:musicplayer>")
    add_dependencies(musicplayer-play-queue-test musicplayer)

    add_test(NAME musicplayer-debug-option COMMAND musicplayer -d --debug --help)
    add_custom_target(musicplayer-debug-option-test-build DEPENDS musicplayer)
    set_tests_properties(musicplayer-debug-option PROPERTIES
        PASS_REGULAR_EXPRESSION "Enable network and updater logs"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 10
        LABELS "ui")

    add_musicplayer_test(musicplayer-settings-dialog-test tests/settings_dialog_test.cpp ui)
    add_musicplayer_test(musicplayer-equalizer-test tests/equalizer_test.cpp ui)

    add_test(NAME musicplayer-spotify-bridge-test
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/spotify_bridge_test.py
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/spotify_bridge.py)
    add_custom_target(musicplayer-spotify-bridge-test-test-build)
    set_tests_properties(musicplayer-spotify-bridge-test PROPERTIES
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;SPOTIFY_COOKIE="
        TIMEOUT 30
        LABELS "ui")

endif()
