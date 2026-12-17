cmake_minimum_required(VERSION 3.20)
project(everything-search LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake")
include(ProjectDefaults)
include(Testing)
include(QtApp)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6SyntaxHighlighting CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)

dotfiles_add_common_qt()
dotfiles_add_dotfiles_qt()

set(RUST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../everything-search")
set(CARGO_TARGET_TRIPLE "x86_64-unknown-linux-gnu")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CARGO_TARGET_SUBDIR "${CARGO_TARGET_TRIPLE}/debug")
    set(CARGO_BUILD_FLAG "")
else()
    set(CARGO_TARGET_SUBDIR "${CARGO_TARGET_TRIPLE}/release")
    set(CARGO_BUILD_FLAG "--release")
endif()

# The Makefiles export CARGO_TARGET_DIR into the RAM build root; presets
# building into /tmp/ram-build also resolve there so no target/ files land on
# the SSD. On-disk builds (RAM_BUILD=0 / CI) fall back to the in-repo target/.
if(DEFINED ENV{CARGO_TARGET_DIR} AND NOT "$ENV{CARGO_TARGET_DIR}" STREQUAL "")
    set(CARGO_TARGET_DIR "$ENV{CARGO_TARGET_DIR}")
elseif(CMAKE_BINARY_DIR MATCHES "^(/tmp/ram-build/[^/]+)")
    set(CARGO_TARGET_DIR "${CMAKE_MATCH_1}/everything-search/target")
else()
    set(CARGO_TARGET_DIR "${RUST_ROOT}/target")
endif()
set(RUST_CORE_LIB "${CARGO_TARGET_DIR}/${CARGO_TARGET_SUBDIR}/libeverything_search_core.a")

# Same optimisation the Makefile applies to local builds; an explicit RUSTFLAGS
# in the environment (CI or a portable package build) wins.
if(DEFINED ENV{RUSTFLAGS} AND NOT "$ENV{RUSTFLAGS}" STREQUAL "")
    set(ES_RUSTFLAGS "$ENV{RUSTFLAGS}")
else()
    set(ES_RUSTFLAGS "-C target-cpu=native")
endif()

# Cargo already tracks what needs recompiling inside the crate; the only
# question this rule answers is whether cargo is invoked at all. A custom target
# is always out of date and ran cargo on every build of this tree; an OUTPUT rule
# with the crate's sources as dependencies is skipped while they are unchanged.
# Cargo stays the owner of the crate: no feature, profile or dependency decision
# is duplicated here.
file(GLOB_RECURSE EVERYTHING_SEARCH_RUST_SOURCES CONFIGURE_DEPENDS
    "${RUST_ROOT}/crates/*/src/*.rs"
    "${RUST_ROOT}/crates/*/Cargo.toml"
    "${RUST_ROOT}/Cargo.toml"
    "${RUST_ROOT}/Cargo.lock")

add_custom_command(
    OUTPUT "${RUST_CORE_LIB}"
    COMMAND ${CMAKE_COMMAND} -E env
            "CARGO_TARGET_DIR=${CARGO_TARGET_DIR}"
            "RUSTFLAGS=${ES_RUSTFLAGS}"
            cargo build ${CARGO_BUILD_FLAG} --target "${CARGO_TARGET_TRIPLE}" --manifest-path "${RUST_ROOT}/Cargo.toml" --package everything-search-core
    WORKING_DIRECTORY "${RUST_ROOT}"
    DEPENDS ${EVERYTHING_SEARCH_RUST_SOURCES}
    COMMENT "Building Rust search core library..."
    VERBATIM
)
# Named so `make -C everything-search-gui rust-core` builds the crate alone.
add_custom_target(cargo-build-rust-core DEPENDS "${RUST_CORE_LIB}")

add_library(everything_search_core STATIC IMPORTED GLOBAL)
set_target_properties(everything_search_core PROPERTIES
    IMPORTED_LOCATION "${RUST_CORE_LIB}"
)
add_dependencies(everything_search_core cargo-build-rust-core)

include(cmake/sources.cmake)

# Keep the window implementation in one archive shared by the app and its
# integration tests. This prevents every Qt Test executable from compiling a
# second copy of the same UI sources and gives non-entry-point behavior a
# stable link boundary.
add_library(everything-search-gui-core STATIC ${EVERYTHING_SEARCH_GUI_CORE_SOURCES})
target_include_directories(everything-search-gui-core PUBLIC src)
target_link_libraries(everything-search-gui-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    KF6::SyntaxHighlighting
    common-qt-code
    common-qt-ui
    common-qt-core
    dotfiles-qt
    everything_search_core
    SQLite3::SQLite3
    m
    dl
    pthread
)
dotfiles_default_options(everything-search-gui-core)
dotfiles_optional_lto(everything-search-gui-core)

add_executable(everything-search ${EVERYTHING_SEARCH_GUI_MAIN})
# Embedded app icon: the window icon and the .desktop entry's Icon= share it.
target_sources(everything-search PRIVATE resources.qrc)
dotfiles_version_stamp(everything-search RELEASE_COMPONENT everything-search-gui
    SCOPES everything-search-gui everything-search
    COMMON_QT_GROUPS core ui code)
dotfiles_default_options(everything-search)
dotfiles_optional_lto(everything-search)
target_link_libraries(everything-search PRIVATE everything-search-gui-core)

install(TARGETS everything-search DESTINATION bin)
install(FILES everything-search.png
    DESTINATION share/icons/hicolor/scalable/apps OPTIONAL)

# Test binaries exist only in a BUILD_TESTING=ON tree (see cmake/Testing.cmake).
if(BUILD_TESTING)
    dotfiles_add_qt_test(everything-search-window
        SOURCES tests/search_window_test.cpp
        LIBRARIES everything-search-gui-core
    )

    dotfiles_add_qt_test(everything-search-window-core
        SOURCES tests/search_window_core_test.cpp
        LIBRARIES everything-search-gui-core
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/mock-bin:$ENV{PATH}"
        TIMEOUT 300
    )

    add_executable(everything-search-tests
        tests/search_model_test.cpp
        src/search_model.h
        src/search_model.cpp
    )
    target_include_directories(everything-search-tests PRIVATE src)
    target_link_libraries(everything-search-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
        common-qt
    )
    dotfiles_default_options(everything-search-tests)
    dotfiles_add_test(everything-search-model everything-search-tests)
    dotfiles_test_build_target(everything-search-model everything-search-tests)
    set_tests_properties(everything-search-model PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(everything-search-actions-tests
        tests/file_actions_test.cpp
    )
    target_include_directories(everything-search-actions-tests PRIVATE src)
    target_link_libraries(everything-search-actions-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Test
        common-qt
    )
    dotfiles_default_options(everything-search-actions-tests)
    dotfiles_add_test(everything-search-actions everything-search-actions-tests)
    dotfiles_test_build_target(everything-search-actions everything-search-actions-tests)
    set_tests_properties(everything-search-actions PROPERTIES
        # A mock gio and wl-copy on PATH: the suite asserts on what the helpers are
        # asked to do, never on the real trash or clipboard.
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${CMAKE_CURRENT_SOURCE_DIR}/tests/mock-bin:$ENV{PATH}"
    )
endif()
