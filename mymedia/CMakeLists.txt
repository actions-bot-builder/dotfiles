cmake_minimum_required(VERSION 3.20)
project(mymedia LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)
include(AppSources)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)

dotfiles_add_common_qt(MEDIA)
dotfiles_load_app_sources(mymedia MYMEDIA)

# --- Shared watchlist data contract ------------------------------------------
# Bakes the digest of openapi.yaml + contracts/ into the binary for
# src/app/contractgate.cpp. The configure dependencies force a re-configure on
# a contract edit, so the stamp cannot go stale.
set(MYMEDIA_WATCHLIST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../watchlistd")
set(MYMEDIA_CONTRACT_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/contract-revision.sh")
file(GLOB_RECURSE MYMEDIA_CONTRACT_FILES CONFIGURE_DEPENDS
    "${MYMEDIA_WATCHLIST_DIR}/contracts/*")
# The script is watched too: it defines what the digest covers, so editing it
# must re-stamp the binary or the daemon and the client disagree.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${MYMEDIA_WATCHLIST_DIR}/openapi.yaml" "${MYMEDIA_CONTRACT_SCRIPT}"
    ${MYMEDIA_CONTRACT_FILES})
set(MYMEDIA_CONTRACT_REVISION "unknown")
set(MYMEDIA_CONTRACT_LOCAL_CHANGES OFF)
if(EXISTS "${MYMEDIA_WATCHLIST_DIR}/openapi.yaml" AND EXISTS "${MYMEDIA_CONTRACT_SCRIPT}")
    # Builds stamp the digest in the binary without mutating the checked-in
    # contract.revision file.
    execute_process(
        COMMAND bash "${MYMEDIA_CONTRACT_SCRIPT}"
        OUTPUT_VARIABLE MYMEDIA_CONTRACT_REVISION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE MYMEDIA_CONTRACT_RESULT
        ERROR_QUIET)
    # Uncommitted contract sources are ahead of origin, so the startup gate skips
    # the origin comparison for such a build.
    execute_process(
        COMMAND bash "${MYMEDIA_CONTRACT_SCRIPT}" --dirty
        RESULT_VARIABLE MYMEDIA_CONTRACT_DIRTY
        ERROR_QUIET)
    if(MYMEDIA_CONTRACT_DIRTY EQUAL 0)
        set(MYMEDIA_CONTRACT_LOCAL_CHANGES ON)
    endif()
    if(NOT MYMEDIA_CONTRACT_RESULT EQUAL 0)
        message(WARNING
            "mymedia: could not compute the watchlist contract revision; "
            "the startup guard will be disabled for this build")
        set(MYMEDIA_CONTRACT_REVISION "unknown")
    endif()
endif()

# Share one app library between the executable and test suites. The request
# metadata header in src/gen is emitted by watchlistd/cmd/gen-userscript-api.
set(MYMEDIA_INCLUDE_DIRS
    src
)

add_library(mymedia-core STATIC ${MYMEDIA_CORE_SOURCES})
# The window and desktop entry share these embedded icons. The resource lives
# in the core library so the test binaries load the same assets.
target_sources(mymedia-core PRIVATE resources.qrc)
target_include_directories(mymedia-core PUBLIC ${MYMEDIA_INCLUDE_DIRS})
# Only the contract gate reads the compiled revision. Keeping these definitions
# off the target command line avoids rebuilding every source and test binary
# whenever watchlistd's contract files change.
set(MYMEDIA_CONTRACT_DEFINITIONS
    "MYMEDIA_CONTRACT_REVISION=\"${MYMEDIA_CONTRACT_REVISION}\"")
if(MYMEDIA_CONTRACT_LOCAL_CHANGES)
    list(APPEND MYMEDIA_CONTRACT_DEFINITIONS MYMEDIA_CONTRACT_LOCAL_CHANGES=1)
endif()
set_source_files_properties(src/app/contractgate.cpp PROPERTIES
    COMPILE_DEFINITIONS "${MYMEDIA_CONTRACT_DEFINITIONS}")
target_link_libraries(mymedia-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    common-qt-media
    common-qt-code
    common-qt-ui
    common-qt-core
    dotfiles-qt
)
# -O2 avoids the high compile time and memory use of -O3 for this app.
dotfiles_default_options(mymedia-core)
dotfiles_release_optimization(mymedia-core -O2)

add_executable(mymedia ${MYMEDIA_MAIN})
dotfiles_version_stamp(mymedia RELEASE_COMPONENT mymedia SCOPES mymedia
    COMMON_QT_GROUPS core ui code media)
dotfiles_default_options(mymedia)
dotfiles_release_optimization(mymedia -O2)
dotfiles_optional_lto(mymedia)

target_link_libraries(mymedia PRIVATE mymedia-core)

install(TARGETS mymedia DESTINATION bin)

# Desktop entries are linked by `scripts/setup_symlinks.py` and `make install`.
# Do not install copies here; that would replace the links.

# Test targets exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    find_program(MYMEDIA_LUA_EXECUTABLE NAMES luajit lua REQUIRED)

    add_library(mymedia-test-support STATIC ${MYMEDIA_TEST_SUPPORT_SOURCES})
    target_include_directories(mymedia-test-support PUBLIC tests)
    target_link_libraries(mymedia-test-support PUBLIC
        mymedia-core
        common-qt-test-utils
        Qt6::Test
    )
    dotfiles_default_options(mymedia-test-support)

    macro(add_mymedia_test target_name source_file label)
        add_executable(${target_name} ${source_file})
        dotfiles_default_options(${target_name})
        target_link_libraries(${target_name} PRIVATE mymedia-test-support Qt6::Test)
        dotfiles_add_test(${target_name} ${target_name})
        dotfiles_test_build_target(${target_name} ${target_name})
        # The suites build their own RAM-backed QTemporaryDir sandbox (see
        # TestEnvironment / TestSupport); only the display platform is CTest's
        # business. Nothing here may point HOME or XDG at a fixed path.
        # The timeout bounds a hung suite, not a slow machine: a concurrent C++
        # superbuild or a sanitizer run can triple a suite's wall clock.
        set_tests_properties(${target_name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        set_tests_properties(${target_name} PROPERTIES TIMEOUT 900 LABELS "${label}")
    endmacro()

    add_mymedia_test(general-test tests/general_test.cpp general)
    add_mymedia_test(media-test tests/media_test.cpp media)
    add_mymedia_test(torrent-stream-test tests/torrent_stream_test.cpp media)
    add_mymedia_test(playback-path-fuzz-test tests/playback_path_fuzz_test.cpp media)
    add_mymedia_test(bookmarks-test tests/bookmarks_test.cpp bookmarks)
    add_mymedia_test(kindle-test tests/kindle_test.cpp kindle)
    add_mymedia_test(rules-test tests/rules_test.cpp rules)
    add_mymedia_test(watchlist-core-test tests/watchlist_core_test.cpp watchlist)
    add_mymedia_test(watchlist-api-models-test tests/watchlist_api_models_test.cpp watchlist)
    add_mymedia_test(watchlist-client-test tests/watchlist_client_test.cpp watchlist)
    add_mymedia_test(watchlist-widget-test tests/watchlist_widget_test.cpp watchlist)
    add_mymedia_test(watchlist-mutations-test tests/watchlist_mutations_test.cpp watchlist)
    add_mymedia_test(watchlist-series-graph-test tests/series_graph_test.cpp watchlist)
    add_mymedia_test(watchlist-watch-order-test tests/watch_order_test.cpp watchlist)
    add_mymedia_test(watchlist-details-test tests/watchlist_details_test.cpp watchlist)
    add_mymedia_test(watchlist-perf-test tests/watchlist_perf_test.cpp watchlist)
    add_mymedia_test(watchlist-contract-test tests/watchlist_contract_test.cpp watchlist)
    add_mymedia_test(media-issues-test tests/media_issues_test.cpp watchlist)

    add_test(NAME mymedia-mpv-next-episode-test
        COMMAND "${MYMEDIA_LUA_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/mpv_next_episode_test.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/mpv/mymedia_next_episode.lua")
    add_custom_target(mymedia-mpv-next-episode-test-test-build)
    set_tests_properties(mymedia-mpv-next-episode-test PROPERTIES
        TIMEOUT 60 LABELS "media")

    # Shared contract fixtures (such as marked_folders.json) live with the
    # daemon that owns them. Define the location once so tests cannot drift
    # from the daemon tree layout.
    set(MYMEDIA_CONTRACT_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/../watchlistd/contracts")
    target_compile_definitions(watchlist-contract-test PRIVATE
        MYMEDIA_CONTRACT_DIR="${MYMEDIA_CONTRACT_DIR}")
    target_compile_definitions(watchlist-perf-test PRIVATE
        MYMEDIA_CONTRACT_DIR="${MYMEDIA_CONTRACT_DIR}")

    # Domain suites: plain C++ and QtCore, no widgets, no event loop. They use
    # GoogleMock for the boundaries (time, process, HTTP) that a Qt Test widget
    # suite can only reach by starting a server or sleeping.
    dotfiles_find_gtest()
    if(DOTFILES_HAVE_GTEST)
        dotfiles_add_gtest(mymedia-domain-gtest
            SOURCES
                tests/watchlist_cache_domain_test.cpp
                tests/support/domain_test_environment.cpp
            LIBRARIES mymedia-core common-qt-test-utils
            TIMEOUT 300
            LABELS "domain")
    endif()

    # Each binary has its own sandbox environment and per-test temp dirs, so the
    # suites run in parallel.

    set(MYMEDIA_DOMAIN_TEST_TARGETS)
    if(DOTFILES_HAVE_GTEST)
        list(APPEND MYMEDIA_DOMAIN_TEST_TARGETS mymedia-domain-gtest)
    endif()

    add_custom_target(mymedia-tests DEPENDS
        ${MYMEDIA_DOMAIN_TEST_TARGETS}
        general-test
        media-test
        torrent-stream-test
        playback-path-fuzz-test
        bookmarks-test
        kindle-test
        rules-test
        watchlist-core-test
        watchlist-api-models-test
        watchlist-client-test
        watchlist-widget-test
        watchlist-mutations-test
        watchlist-series-graph-test
        watchlist-watch-order-test
        watchlist-details-test
        watchlist-perf-test
        watchlist-contract-test
        media-issues-test
    )
endif()

option(DOTFILES_ENABLE_FUZZERS "Build libFuzzer targets for mymedia parsers" OFF)

# Fuzzers are test targets: they need the CTest smoke registrations below.
if(DOTFILES_ENABLE_FUZZERS AND BUILD_TESTING)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "DOTFILES_ENABLE_FUZZERS requires Clang (libFuzzer).")
    endif()

    add_library(mymedia-fuzz-core STATIC ${MYMEDIA_CORE_SOURCES})
    target_include_directories(mymedia-fuzz-core PUBLIC ${MYMEDIA_INCLUDE_DIRS})
    target_link_libraries(mymedia-fuzz-core PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
        common-qt
        dotfiles-qt
    )
    dotfiles_default_options(mymedia-fuzz-core)
    # No explicit -g: RelWithDebInfo already gets line tables from
    # dotfiles_default_options(), and a later -g would override them.
    target_compile_options(mymedia-fuzz-core PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
    target_link_options(mymedia-fuzz-core PRIVATE -fsanitize=address,undefined)

    macro(add_mymedia_fuzzer target_name source_file)
        add_executable(${target_name} ${source_file})
        dotfiles_default_options(${target_name})
        target_link_libraries(${target_name} PRIVATE mymedia-fuzz-core)
        target_compile_options(${target_name} PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=fuzzer,address,undefined)
        dotfiles_add_test(${target_name}-smoke ${target_name}
            -max_total_time=5 -rss_limit_mb=2048)
        dotfiles_test_build_target(${target_name}-smoke ${target_name})
        set_tests_properties(${target_name}-smoke PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"
            TIMEOUT 300
            LABELS "fuzz"
        )
    endmacro()

    add_mymedia_fuzzer(mymedia-fuzz-media-parsers tests/fuzz/fuzz_media_parsers.cpp)
    add_mymedia_fuzzer(mymedia-fuzz-koreader-kindle tests/fuzz/fuzz_koreader_kindle.cpp)
    add_mymedia_fuzzer(mymedia-fuzz-json-contracts tests/fuzz/fuzz_json_contracts.cpp)

    add_custom_target(mymedia-fuzzers DEPENDS
        mymedia-fuzz-media-parsers
        mymedia-fuzz-koreader-kindle
        mymedia-fuzz-json-contracts
    )
endif()
