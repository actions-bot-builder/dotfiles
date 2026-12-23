cmake_minimum_required(VERSION 3.20)

# CMake reads VERSION directly. The Python package metadata keeps a copy
# verified by scripts/check_version.py.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" COMMON_QT_VERSION LIMIT_COUNT 1)
if(COMMON_QT_VERSION STREQUAL "")
    message(FATAL_ERROR "VERSION is empty; run scripts/check_version.py --set X.Y.Z")
endif()
project(common-qt VERSION ${COMMON_QT_VERSION} LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Standalone CommonQt builds do not load cmake/ProjectDefaults.cmake, so they
# declare the same opt-in dev-build flag (default off). The superbuild already
# defines it and forwards it to every native target.
if(NOT DEFINED DOTFILES_DEV_BUILD)
    option(DOTFILES_DEV_BUILD "Mark native C++ builds as development builds" OFF)
    if(DOTFILES_DEV_BUILD)
        add_compile_definitions(DOTFILES_DEV_BUILD=1)
    endif()
endif()

set(DOTFILES_CXX_STANDARD 23 CACHE STRING
    "C++ standard for the native application tree (20, 23, or 26)")
set_property(CACHE DOTFILES_CXX_STANDARD PROPERTY STRINGS 20 23 26)
set(CMAKE_CXX_STANDARD "${DOTFILES_CXX_STANDARD}")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Standalone CommonQt builds need the same cross-tree compiler lock as the
# applications superbuild.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/CppCompileGuard.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/CppCompileGuard.cmake")
endif()

# Standalone CommonQt builds do not load cmake/ProjectDefaults.cmake, so
# they include the shared job pool themselves. When the superbuild adds this
# directory, that module is already loaded and this include is a no-op: the
# parent's budget-sized pool must not be replaced by a subproject default.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/CompileJobPool.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/CompileJobPool.cmake")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network DBus)
option(COMMON_QT_BUILD_MEDIA "Build audio and media helpers that require LuaJIT/mpv" ON)
if(COMMON_QT_BUILD_MEDIA)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LUAJIT REQUIRED IMPORTED_TARGET luajit)
    pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
    pkg_check_modules(TAGLIB QUIET IMPORTED_TARGET taglib)
else()
    set(TAGLIB_FOUND FALSE)
endif()
find_package(KF6WindowSystem QUIET)
find_package(KF6SyntaxHighlighting QUIET)

include(cmake/WaylandWindowMenu.cmake)
include(cmake/WaylandWindowTiling.cmake)

option(COMMON_QT_USE_PRIVATE_WAYLAND_API
    "Enable optional Qt private Wayland window menu and tiling integration" ON)

# The client-drawn titlebar's right-click hands the compositor back to its own
# window menu. Everything it needs is optional; see the module for why, and for
# the one Qt private interface it costs. Without it the right-click is a no-op.
set(COMMONUI_HAVE_WAYLAND_WINDOW_MENU OFF)
# Qt 6.7+ keeps xdg_toplevel's tiled edges in QWaylandWindow, but does not
# expose them through QWindow::windowStates(). Keep this private integration
# optional for builds without the matching Qt Wayland development module.
set(COMMONUI_HAVE_WAYLAND_WINDOW_TILING OFF)
if(COMMON_QT_USE_PRIVATE_WAYLAND_API)
    commonqt_find_wayland_window_menu()
    commonqt_find_wayland_window_tiling()
endif()

option(COMMON_QT_BUILD_TESTS "Build common-qt unit tests" OFF)
option(COMMON_QT_BUILD_STYLE_PLUGIN "Build the qcommonuistyle Qt style plugin" ON)
option(COMMON_QT_BUILD_GALLERY "Build the commonui style gallery" OFF)
option(COMMON_QT_BUILD_PYTHON_BINDINGS "Build the commonui_widgets PySide6 extension" OFF)
option(COMMON_QT_BUILD_QML_PLUGINS "Build the CommonUi QML runtime plugins in this CMake tree" OFF)
option(COMMON_QT_BUILD_API_DOCS "Regenerate API.md from headers in this checkout" OFF)
option(COMMON_QT_BUILD_FUZZERS "Build Clang libFuzzer targets for public input parsers" OFF)
option(COMMON_QT_BUILD_SNAPSHOT_TESTS
    "Build the pixel-snapshot suites (they assume this machine's font rasterization)" ON)
option(COMMON_QT_INSTALL_DEVELOPMENT
    "Install C++ headers, static archives, and the CMake package" ON)

if(COMMON_QT_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "COMMON_QT_BUILD_FUZZERS requires Clang/libFuzzer")
    endif()
    add_link_options(-fsanitize=address,undefined)
endif()

if(COMMON_QT_BUILD_PYTHON_BINDINGS)
    find_package(Python 3 REQUIRED COMPONENTS Interpreter Development.Module)
    set(COMMON_QT_PYTHON_INSTALL_DIR
        "lib/python${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}/site-packages" CACHE STRING
        "Install directory for the commonui Python modules")
endif()

function(commonqt_add_qt_test name)
    cmake_parse_arguments(ARG "" "TIMEOUT" "SOURCES;LIBRARIES;ENVIRONMENT;LABELS" ${ARGN})
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "commonqt_add_qt_test(${name}): SOURCES is required")
    endif()
    add_executable(${name} ${ARG_SOURCES} test/process_sandbox_main.cpp)
    target_include_directories(${name} PRIVATE test)
    target_link_libraries(${name} PRIVATE Qt6::Test ${ARG_LIBRARIES})
    common_qt_default_options(${name})
    add_test(NAME ${name} COMMAND $<TARGET_FILE:${name}>)
    if(ARG_ENVIRONMENT)
        set(_test_environment "${ARG_ENVIRONMENT}")
    else()
        set(_test_environment "QT_QPA_PLATFORM=offscreen")
    endif()
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${_test_environment}")
    if(ARG_TIMEOUT)
        set_tests_properties(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
    endif()
    if(ARG_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${ARG_LABELS}")
    endif()
    add_custom_target(${name}-test-build DEPENDS ${name})
endfunction()

include(cmake/sources.cmake)

# sources.cmake lists repository-relative paths, so the entries have to match
# that spelling; an absolute path here silently removes nothing and the build
# then fails on the KF6 headers that are not installed.
if(NOT KF6SyntaxHighlighting_FOUND)
    list(REMOVE_ITEM COMMON_QT_LIB_CODE_SOURCES
        "src/code/syntax_highlighter.cpp")
    list(REMOVE_ITEM COMMON_QT_LIB_CODE_HEADERS
        "include/common-qt/syntax_highlighter.h")
endif()

# Groups expose Qt Core by default. UI and media modules are attached only to
# the targets whose public headers and implementation require them.
function(common_qt_default_options target)
    target_compile_features(${target} PUBLIC cxx_std_${DOTFILES_CXX_STANDARD})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        if(COMMON_QT_BASIC_CHECKS)
            target_compile_options(${target} PRIVATE -pipe -Wall)
        else()
            target_compile_options(${target} PRIVATE -pipe -Wall -Wextra)
        endif()
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${target} PRIVATE
                $<$<CONFIG:RelWithDebInfo>:-gline-tables-only>)
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE $<$<CONFIG:RelWithDebInfo>:-g1>)
        endif()
    endif()
    if(COMMON_QT_BUILD_FUZZERS)
        target_compile_options(${target} PRIVATE
            -fsanitize=fuzzer-no-link,address,undefined
            -fno-omit-frame-pointer)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
       CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
        target_compile_options(${target} PRIVATE
            -Wlifetime-safety-permissive
            -Wlifetime-safety-validations)
    endif()
    if(DOTFILES_ENABLE_UNSAFE_BUFFER_WARNINGS AND
       CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
       CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16)
        target_compile_options(${target} PRIVATE -Wunsafe-buffer-usage)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(${target} PRIVATE
            $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:_GLIBCXX_ASSERTIONS>)
    endif()
    if(COMMON_QT_ENABLE_LTO)
        set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
endfunction()

function(common_qt_archive target)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Standalone builds do not inherit the repository superbuild's global
    # include paths. Keep the compatibility header available to this target
    # without leaking the repository-private include path into installed users.
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
    )
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    common_qt_default_options(${target})
endfunction()

function(common_qt_group target)
    common_qt_archive(${target})
    target_link_libraries(${target} PUBLIC Qt6::Core)
endfunction()

# These helpers are UI services that were historically placed in `core` even
# though their public APIs expose Qt Gui/Widgets types. Keep the generated
# inventory authoritative while compiling them with the UI target instead.
set(COMMON_QT_CORE_UI_SUPPORT_SOURCES
    src/core/browser_launcher.cpp
    src/core/extended_selection.cpp
    src/core/image_utils.cpp
    src/core/issue_log.cpp
    src/core/reorder_mime.cpp
    src/core/text_utils.cpp
)
set(COMMON_QT_CORE_UI_SUPPORT_HEADERS
    include/common-qt/browser_launcher.h
    include/common-qt/extended_selection.h
    include/common-qt/image_utils.h
    include/common-qt/issue_log.h
    include/common-qt/reorder_mime.h
    include/common-qt/text_utils.h
)
list(REMOVE_ITEM COMMON_QT_LIB_CORE_SOURCES ${COMMON_QT_CORE_UI_SUPPORT_SOURCES})
list(REMOVE_ITEM COMMON_QT_LIB_CORE_HEADERS ${COMMON_QT_CORE_UI_SUPPORT_HEADERS})

list(FILTER COMMON_QT_LIB_CORE_SOURCES EXCLUDE REGEX "/debouncer\\.cpp$")
list(FILTER COMMON_QT_LIB_CORE_HEADERS EXCLUDE REGEX "/debouncer\\.h$")
add_library(common-qt-debouncer STATIC
    src/core/debouncer.cpp
    include/common-qt/debouncer.h
)
common_qt_archive(common-qt-debouncer)
target_link_libraries(common-qt-debouncer PUBLIC Qt6::Core)
set_target_properties(common-qt-debouncer PROPERTIES EXPORT_NAME Debouncer)

# Only benchmark builds opt in. Independent release binaries remain standalone.
option(COMMON_QT_EXPERIMENTAL_SHARED "Build versioned Core and UI DSOs for local measurement" OFF)
set(common_qt_linkage STATIC)
if(COMMON_QT_EXPERIMENTAL_SHARED)
    set(common_qt_linkage SHARED)
endif()
add_library(common-qt-core ${common_qt_linkage}
    ${COMMON_QT_LIB_CORE_SOURCES}
    ${COMMON_QT_LIB_CORE_HEADERS}
)
common_qt_group(common-qt-core)
target_link_libraries(common-qt-core PUBLIC Qt6::Network Qt6::DBus)
target_link_libraries(common-qt-core PUBLIC common-qt-debouncer)
set_target_properties(common-qt-core PROPERTIES EXPORT_NAME Core)

# The style core is compiled once as an OBJECT library so the same object files
# feed both the static library every C++ app links and the standalone plugin
# PySide6 loads. The plugin cannot link the static archive: it would carry the
# whole widget library into a .so whose only job is to construct a QStyle.
file(GLOB COMMONUI_STYLE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/style/*.cpp")
# sources.cmake lists repository-relative paths (`src/ui/style/...`), so the
# exclusion has to accept that spelling as well as an absolute one. A leading
# `/` alone matches neither of the relative entries, and the archive then gets a
# second copy of every style source compiled without the object library's
# defines -- the copy the linker picks, silently dropping the Wayland window
# menu and any other object-library-only define.
list(FILTER COMMON_QT_LIB_UI_SOURCES EXCLUDE REGEX "(^|/)src/ui/style/")
if(COMMON_QT_LIB_UI_SOURCES MATCHES "src/ui/style/")
    message(FATAL_ERROR
        "Style sources must only be built by commonui-style-objects: a second copy "
        "in common-qt-ui is compiled without the object library's defines and wins "
        "the link, silently disabling whatever those defines enable")
endif()
list(FILTER COMMON_QT_LIB_UI_HEADERS EXCLUDE REGEX "/proxy_style\\.h$")
# ThemeWatcher's meta-object has to live in the object library too: the plugin
# embeds those objects without the rest of the UI archive.
list(FILTER COMMON_QT_LIB_UI_HEADERS EXCLUDE REGEX "/theme\\.h$")
# RowSelectionDelegate is a QObject the app style installs, so its meta-object
# (and the vtable moc emits with it) belongs beside the style sources, or the
# plugin loads with an undefined vtable and QStyleFactory::create() fails.
list(FILTER COMMON_QT_LIB_UI_HEADERS EXCLUDE REGEX "/row_selection_delegate\\.h$")

add_library(commonui-theme-core INTERFACE)
target_include_directories(commonui-theme-core INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/style")
target_link_libraries(commonui-theme-core INTERFACE Qt6::Core Qt6::Gui)

add_library(commonui-style-objects OBJECT
    ${COMMONUI_STYLE_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/include/common-qt/proxy_style.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/common-qt/theme.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/common-qt/row_selection_delegate.h
)
set_target_properties(commonui-style-objects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(commonui-style-objects PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(commonui-style-objects PRIVATE commonui-theme-core)
target_link_libraries(commonui-style-objects PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    common-qt-core
)
if(COMMONUI_HAVE_WAYLAND_WINDOW_MENU)
    target_sources(commonui-style-objects PRIVATE "${COMMONUI_XDG_SHELL_HEADER}")
    target_compile_definitions(commonui-style-objects
        PRIVATE COMMONUI_HAVE_WAYLAND_WINDOW_MENU)
    # SYSTEM keeps the generated protocol header out of diagnostics: it is
    # produced by wayland-scanner, not by this project, and its NULL-based
    # marshalling would otherwise show up in every clang-tidy run that parses
    # the style sources.
    target_include_directories(commonui-style-objects SYSTEM
        PRIVATE "${COMMONUI_XDG_SHELL_INCLUDE_DIR}")
    target_link_libraries(commonui-style-objects PRIVATE
        Qt6::GuiPrivate PkgConfig::WAYLAND_CLIENT)
endif()
if(COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
    target_compile_definitions(commonui-style-objects
        PRIVATE COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
    target_link_libraries(commonui-style-objects PRIVATE Qt6::WaylandClientPrivate)
endif()
common_qt_default_options(commonui-style-objects)

# Separate moc targets let the extension link just the classes it wraps.
list(FILTER COMMON_QT_LIB_UI_SOURCES EXCLUDE REGEX "/search_line_edit\\.cpp$")
list(FILTER COMMON_QT_LIB_UI_HEADERS EXCLUDE REGEX "/search_line_edit\\.h$")
add_library(common-qt-search-line-edit STATIC
    src/ui/search_line_edit.cpp
    include/common-qt/search_line_edit.h
)
common_qt_archive(common-qt-search-line-edit)
target_link_libraries(common-qt-search-line-edit PUBLIC Qt6::Widgets PRIVATE common-qt-debouncer)
set_target_properties(common-qt-search-line-edit PROPERTIES EXPORT_NAME SearchLineEdit)

list(FILTER COMMON_QT_LIB_UI_SOURCES EXCLUDE REGEX "/inline_completer\\.cpp$")
list(FILTER COMMON_QT_LIB_UI_HEADERS EXCLUDE REGEX "/inline_completer\\.h$")
add_library(common-qt-inline-completer STATIC
    src/ui/inline_completer.cpp
    include/common-qt/inline_completer.h
)
common_qt_archive(common-qt-inline-completer)
target_link_libraries(common-qt-inline-completer PUBLIC Qt6::Widgets)
set_target_properties(common-qt-inline-completer PROPERTIES EXPORT_NAME InlineCompleter)

add_library(common-qt-ui ${common_qt_linkage}
    ${COMMON_QT_LIB_UI_SOURCES}
    ${COMMON_QT_LIB_UI_HEADERS}
    ${COMMON_QT_CORE_UI_SUPPORT_SOURCES}
    ${COMMON_QT_CORE_UI_SUPPORT_HEADERS}
    $<TARGET_OBJECTS:commonui-style-objects>
)
common_qt_group(common-qt-ui)
target_link_libraries(common-qt-ui PUBLIC Qt6::Gui Qt6::Widgets Qt6::Network)
target_link_libraries(common-qt-ui PUBLIC
    common-qt-core common-qt-search-line-edit common-qt-inline-completer)
if(KF6WindowSystem_FOUND)
    target_compile_definitions(common-qt-ui PUBLIC HAVE_KF6_WINDOWSYSTEM)
    target_link_libraries(common-qt-ui PUBLIC KF6::WindowSystem)
endif()
if(COMMONUI_HAVE_WAYLAND_WINDOW_MENU)
    # The style objects are archived into this library, so whatever they call
    # has to be on the link line of every app that links the archive. A bare
    # library name is what the exported package can carry; the private QtGui
    # headers are compile-time only and stay out of the interface.
    target_link_libraries(common-qt-ui PRIVATE wayland-client)
endif()
if(COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
    # The static archive calls QtWaylandClient's tiled-state accessor.
    target_link_libraries(common-qt-ui PRIVATE Qt6::WaylandClient)
endif()
set_target_properties(common-qt-ui PROPERTIES EXPORT_NAME UI)
if(COMMON_QT_EXPERIMENTAL_SHARED)
    # Pin the complete source version. A patch release can change C++ ABI.
    set_target_properties(common-qt-core common-qt-ui PROPERTIES
        VERSION "${PROJECT_VERSION}" SOVERSION "${PROJECT_VERSION}"
        INSTALL_RPATH "$ORIGIN" BUILD_RPATH_USE_ORIGIN ON)
endif()

if(COMMON_QT_BUILD_MEDIA)
    list(FILTER COMMON_QT_LIB_MEDIA_SOURCES EXCLUDE REGEX "/audio_metadata_io\\.cpp$")
    list(FILTER COMMON_QT_LIB_MEDIA_HEADERS EXCLUDE REGEX "/audio_metadata_io\\.h$")
    list(REMOVE_ITEM COMMON_QT_LIB_MEDIA_HEADERS
        "include/common-qt/file_preview_audio_provider.h")

    add_library(common-qt-media STATIC
        ${COMMON_QT_LIB_MEDIA_SOURCES}
        ${COMMON_QT_LIB_MEDIA_HEADERS}
    )
    common_qt_group(common-qt-media)
    target_link_libraries(common-qt-media PUBLIC
        common-qt-ui
        common-qt-core
        PkgConfig::LUAJIT
        PkgConfig::MPV)
    target_sources(common-qt-media PRIVATE resources/media_lua_logic.qrc)
    set_target_properties(common-qt-media PROPERTIES EXPORT_NAME Media)

    if(TARGET PkgConfig::TAGLIB)
        add_library(common-qt-media-tags STATIC
            src/media/audio_metadata_io.cpp
            include/common-qt/audio_metadata_io.h
        )
        common_qt_group(common-qt-media-tags)
        target_link_libraries(common-qt-media-tags PUBLIC common-qt-media PkgConfig::TAGLIB)
        set_target_properties(common-qt-media-tags PROPERTIES EXPORT_NAME MediaTags)
    endif()
endif()

# The audio widget is a separate opt-in library. The general code group can
# preview text, images, video and folders without linking the media stack.
list(FILTER COMMON_QT_LIB_CODE_SOURCES EXCLUDE REGEX "/file_preview_audio\\.cpp$")
list(FILTER COMMON_QT_LIB_CODE_SOURCES EXCLUDE REGEX "/file_preview_audio\\.h$")

add_library(common-qt-code STATIC
    ${COMMON_QT_LIB_CODE_SOURCES}
    ${COMMON_QT_LIB_CODE_HEADERS}
)
common_qt_group(common-qt-code)
target_link_libraries(common-qt-code PUBLIC common-qt-ui common-qt-core)
if(KF6SyntaxHighlighting_FOUND)
    target_compile_definitions(common-qt-code PRIVATE COMMON_QT_HAS_SYNTAX_HIGHLIGHTING)
    target_compile_definitions(common-qt-code PUBLIC HAVE_KF6_SYNTAX_HIGHLIGHTING)
    target_link_libraries(common-qt-code PUBLIC KF6::SyntaxHighlighting)
endif()
set_target_properties(common-qt-code PROPERTIES EXPORT_NAME Code)

if(COMMON_QT_BUILD_MEDIA)
    add_library(common-qt-preview-audio STATIC
        src/code/file_preview_audio.cpp
        src/code/file_preview_audio.h
        include/common-qt/file_preview_audio_provider.h
    )
    common_qt_group(common-qt-preview-audio)
    target_link_libraries(common-qt-preview-audio PUBLIC
        common-qt-code common-qt-media common-qt-ui)
    if(TARGET common-qt-media-tags)
        target_link_libraries(common-qt-preview-audio PRIVATE common-qt-media-tags)
        target_compile_definitions(common-qt-preview-audio PRIVATE COMMON_QT_HAS_MEDIA_TAGS)
    endif()
    set_target_properties(common-qt-preview-audio PROPERTIES EXPORT_NAME PreviewAudio)
endif()

# Keep the resource in the UI archive, where icons.cpp calls
# Q_INIT_RESOURCE(custom_icons). The qrc aliases preserve :/icons/<file>.svg.
target_sources(common-qt-ui PRIVATE icons/custom_icons.qrc)

# The whole library for tests and for callers that do not care which group a
# symbol comes from. Apps should link the groups they actually use instead.
add_library(common-qt INTERFACE)
target_link_libraries(common-qt INTERFACE common-qt-code common-qt-ui common-qt-core)
if(COMMON_QT_BUILD_MEDIA)
    target_link_libraries(common-qt INTERFACE
        $<BUILD_INTERFACE:common-qt-media>
        $<BUILD_INTERFACE:common-qt-preview-audio>)
endif()
target_include_directories(common-qt INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
set_target_properties(common-qt PROPERTIES EXPORT_NAME CommonQt)
if(KF6WindowSystem_FOUND)
    target_compile_definitions(common-qt INTERFACE HAVE_KF6_WINDOWSYSTEM)
endif()
if(KF6SyntaxHighlighting_FOUND)
    target_compile_definitions(common-qt INTERFACE HAVE_KF6_SYNTAX_HIGHLIGHTING)
endif()

# Standalone style plugin: `qcommonuistyle.so` with no PREFIX, so Qt's plugin
# loader finds it by the file name it expects for a style plugin. It embeds the
# same objects as the static library, so a Python app gets the identical style
# with live theme reload and nothing else from common-qt.
if(COMMON_QT_BUILD_STYLE_PLUGIN)
    add_library(commonui-style-plugin MODULE
        plugin/commonuistyleplugin.cpp
        plugin/commonuistyleplugin.h
        plugin/commonuistyle.json
    )
    set_target_properties(commonui-style-plugin PROPERTIES
        PREFIX ""
        OUTPUT_NAME "qcommonuistyle"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/styles"
    )
    target_include_directories(commonui-style-plugin PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(commonui-style-plugin PRIVATE
        commonui-style-objects
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
    )
    if(COMMONUI_HAVE_WAYLAND_WINDOW_MENU)
        target_link_libraries(commonui-style-plugin PRIVATE PkgConfig::WAYLAND_CLIENT)
    endif()
    if(COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
        target_link_libraries(commonui-style-plugin PRIVATE Qt6::WaylandClient)
    endif()
    common_qt_default_options(commonui-style-plugin)
endif()

if(COMMON_QT_BUILD_STYLE_PLUGIN)
    set(COMMON_QT_STYLE_PLUGIN_INSTALL_DIR "" CACHE STRING
        "Install directory override for the qcommonuistyle Qt plugin")
    set(commonui_plugin_install_dir "${COMMON_QT_STYLE_PLUGIN_INSTALL_DIR}")
    if(commonui_plugin_install_dir STREQUAL "")
        set(commonui_plugin_install_dir "${CMAKE_INSTALL_LIBDIR}/qt6/plugins/styles")
        if(TARGET Qt6::qtpaths AND NOT CMAKE_CROSSCOMPILING)
            get_target_property(commonui_qtpaths Qt6::qtpaths IMPORTED_LOCATION)
            if(NOT commonui_qtpaths)
                get_target_property(commonui_qtpaths_configs Qt6::qtpaths IMPORTED_CONFIGURATIONS)
                if(commonui_qtpaths_configs)
                    list(GET commonui_qtpaths_configs 0 commonui_qtpaths_config)
                    get_target_property(commonui_qtpaths Qt6::qtpaths
                        "IMPORTED_LOCATION_${commonui_qtpaths_config}")
                endif()
            endif()
            if(commonui_qtpaths)
                execute_process(COMMAND "${commonui_qtpaths}" --plugin-dir
                    OUTPUT_VARIABLE commonui_qt_plugins
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE commonui_qtpaths_result)
                if(commonui_qtpaths_result STREQUAL "0" AND IS_ABSOLUTE "${commonui_qt_plugins}")
                    file(RELATIVE_PATH commonui_qt_plugin_relative
                        "${CMAKE_INSTALL_PREFIX}" "${commonui_qt_plugins}")
                    if(NOT commonui_qt_plugin_relative MATCHES "^[.][.](/|$)"
                       AND NOT IS_ABSOLUTE "${commonui_qt_plugin_relative}")
                        set(commonui_plugin_install_dir "${commonui_qt_plugin_relative}/styles")
                    endif()
                endif()
            endif()
        endif()
    endif()
    # A Python-only wheel gets its own copy beside the module (see bindings/),
    # so it does not also need the C++ prefix's lib/qt6 tree.
    if(COMMON_QT_INSTALL_DEVELOPMENT OR NOT COMMON_QT_BUILD_PYTHON_BINDINGS)
        install(TARGETS commonui-style-plugin
            LIBRARY DESTINATION "${commonui_plugin_install_dir}")
    endif()
endif()

if(COMMON_QT_INSTALL_DEVELOPMENT)
    install(TARGETS
            common-qt-debouncer
            common-qt-core
            common-qt-search-line-edit
            common-qt-inline-completer
            common-qt-ui
            common-qt-code
            EXPORT CommonQtTargets
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    if(COMMON_QT_BUILD_MEDIA)
        install(TARGETS common-qt-media common-qt-preview-audio
                EXPORT CommonQtTargets
                ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    endif()
    if(TARGET common-qt-media-tags)
        install(TARGETS common-qt-media-tags
                EXPORT CommonQtTargets
                ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    endif()
    install(TARGETS common-qt EXPORT CommonQtTargets)
    install(DIRECTORY include/common-qt/
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/common-qt")
    install(EXPORT CommonQtTargets
            FILE CommonQtTargets.cmake
            NAMESPACE CommonQt::
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/CommonQt")

    configure_package_config_file(
        cmake/CommonQtConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/CommonQtConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/CommonQt")
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/CommonQtConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMinorVersion)
    install(FILES
            "${CMAKE_CURRENT_BINARY_DIR}/CommonQtConfig.cmake"
            "${CMAKE_CURRENT_BINARY_DIR}/CommonQtConfigVersion.cmake"
            DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/CommonQt")
endif()
install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/commonui")
install(DIRECTORY licenses/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/commonui/licenses")

# Real build target for the Makefile's `all` (cmake --build --target <name>):
# an INTERFACE library has no build rules of its own.
add_custom_target(common-qt-all DEPENDS
    common-qt-core
    common-qt-ui
    common-qt-code
)
if(COMMON_QT_BUILD_MEDIA)
    add_dependencies(common-qt-all common-qt-media common-qt-preview-audio)
endif()
if(COMMON_QT_BUILD_STYLE_PLUGIN)
    add_dependencies(common-qt-all commonui-style-plugin)
endif()
if(TARGET common-qt-media-tags)
    add_dependencies(common-qt-all common-qt-media-tags)
endif()

# API documentation is generated from this source package. Keep it out of the
# default library build so installed-package consumers do not need Python.
if(COMMON_QT_BUILD_API_DOCS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(COMMON_QT_DOC_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_api_docs.py")
    if(NOT EXISTS "${COMMON_QT_DOC_SCRIPT}")
        message(FATAL_ERROR "COMMON_QT_BUILD_API_DOCS requires the repository documentation generator")
    endif()
    file(GLOB COMMON_QT_PUBLIC_HEADERS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/include/common-qt/*.h")
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/API.md"
        COMMAND "${Python3_EXECUTABLE}" "${COMMON_QT_DOC_SCRIPT}"
                --include-dir "${CMAKE_CURRENT_SOURCE_DIR}/include/common-qt"
                --output "${CMAKE_CURRENT_SOURCE_DIR}/API.md"
        DEPENDS ${COMMON_QT_PUBLIC_HEADERS} "${COMMON_QT_DOC_SCRIPT}"
        COMMENT "Regenerating common-qt API.md"
        VERBATIM
    )
    add_custom_target(common-qt-api-docs DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/API.md")
    add_dependencies(common-qt-core common-qt-api-docs)
endif()

# The gallery is the manual visual pass for the style: it links no common-qt
# library and loads `commonui` through QStyleFactory, so it renders exactly what
# a PySide6 process gets from the plugin. It uses only the header-only property
# contract, which is why the include directory is added without a library link.
if(COMMON_QT_BUILD_GALLERY)
    add_executable(commonui-gallery gallery/main.cpp)
    target_include_directories(commonui-gallery PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(commonui-gallery PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    common_qt_default_options(commonui-gallery)
    install(TARGETS commonui-gallery RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    if(COMMON_QT_BUILD_STYLE_PLUGIN)
        add_dependencies(commonui-gallery commonui-style-plugin)
    endif()
endif()

# Test helpers are linked by app suites (musicplayer, mymedia) as well as by
# common-qt's own, so they follow BUILD_TESTING alone: a standalone app build
# defaults BUILD_TESTING=ON and needs the target, while the install path
# (BUILD_TESTING=OFF) creates no test target at all. common-qt-test-utils stays
# its own target rather than being folded into common-qt, so the library an app
# installs never carries test code.
if(BUILD_TESTING)
    add_library(common-qt-test-utils STATIC
        test/mock_http_server.cpp
        test/mock_http_server.h
        test/test_environment.cpp
        test/test_environment.h
    )
    target_include_directories(common-qt-test-utils PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/test
    )
    target_link_libraries(common-qt-test-utils PUBLIC
        Qt6::Core
        Qt6::Network
    )
    common_qt_default_options(common-qt-test-utils)
endif()

# The library's own suites additionally need COMMON_QT_BUILD_TESTS, off by
# default so an app that pulls common-qt in as a subdirectory does not build
# them. A distribution or a project test target turns it on explicitly.
if(COMMON_QT_BUILD_TESTS AND BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)

    # Suites that also link the mock HTTP server / XDG sandbox helpers.
    set(COMMON_QT_TEST_UTILS_SUITES
        color_picker_test.cpp
        network_image_cache_test.cpp
        table_widget_test.cpp
        master_detail_view_test.cpp
        persisted_splitter_test.cpp
        test_utils_test.cpp
        component_helpers_test.cpp
    )

    # Pixel coordinates in these suites are logical pixels. Ignore the desktop
    # session's scaling and platform theme so CTest always captures at 1x.
    set(COMMON_UI_PAINT_TEST_ENVIRONMENT
        "QT_SCALE_FACTOR=1"
        "QT_SCREEN_SCALE_FACTORS="
        "QT_FONT_DPI=96"
        "QT_STYLE_OVERRIDE="
        "QT_QPA_PLATFORMTHEME=")

    # The find bar resolves its font through fontconfig, so the distro's
    # default sans decides its metrics. Pin
    # sans-serif to the bundled Atkinson files (tests/snapshots/fonts) so the
    # same TTFs render the baselines everywhere; otherwise a baseline produced
    # on a workstation fails on the CI image, or the next rebuild of it.
    set(COMMON_QT_SNAPSHOT_FONT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests/snapshots/fonts")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/snapshots/fontconfig.conf.in"
        "${CMAKE_CURRENT_BINARY_DIR}/snapshots/fontconfig.conf" @ONLY)
    set(COMMON_QT_SNAPSHOT_FONTCONFIG
        "${CMAKE_CURRENT_BINARY_DIR}/snapshots/fontconfig.conf")

    foreach(suite IN LISTS COMMON_QT_TEST_SUITES)
        if(suite STREQUAL "syntax_highlighter_test.cpp" AND NOT KF6SyntaxHighlighting_FOUND)
            continue()
        endif()
        if(suite STREQUAL "audio_metadata_io_test.cpp" AND NOT TARGET common-qt-media-tags)
            continue()
        endif()
        # Snapshot baselines encode one machine's FreeType/HarfBuzz/KF6
        # rendering. Distro packagers on another stack can configure this off (or
        # exclude the `snapshot` label) instead of chasing false-positive diffs.
        if(suite STREQUAL "style_snapshot_test.cpp" AND NOT COMMON_QT_BUILD_SNAPSHOT_TESTS)
            continue()
        endif()
        get_filename_component(suite_name "${suite}" NAME_WE)
        string(REPLACE "_" "-" suite_name "${suite_name}")
        set(suite_libs common-qt)
        set(suite_environment "QT_QPA_PLATFORM=offscreen")
        if(suite IN_LIST COMMON_QT_TEST_UTILS_SUITES)
            list(APPEND suite_libs common-qt-test-utils)
        endif()
        if(suite STREQUAL "audio_metadata_io_test.cpp")
            list(APPEND suite_libs common-qt-media-tags)
        endif()
        if(suite STREQUAL "style_snapshot_test.cpp")
            list(APPEND suite_environment
                ${COMMON_UI_PAINT_TEST_ENVIRONMENT}
                "FONTCONFIG_FILE=${COMMON_QT_SNAPSHOT_FONTCONFIG}"
                "LC_ALL=C.UTF-8"
                "LANGUAGE=C"
                "DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null"
                "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/dev/null")
        endif()
        # The style suite also loads the installed plugin, which is what a
        # PySide6 process does. Pointing QT_PLUGIN_PATH at the build tree keeps
        # the test independent of the developer's system Qt plugin directory.
        if(suite STREQUAL "proxy_style_test.cpp" OR suite STREQUAL "score_badge_test.cpp")
            list(APPEND suite_environment ${COMMON_UI_PAINT_TEST_ENVIRONMENT})
            if(COMMON_QT_BUILD_STYLE_PLUGIN)
                list(APPEND suite_environment "QT_PLUGIN_PATH=${CMAKE_BINARY_DIR}/plugins")
            endif()
        endif()
        # Both notification paths are asserted against stand-ins: a dead bus
        # address for the sessionBus() call and a recording notify-send on PATH.
        # Nothing in that suite can reach the tester's desktop.
        if(suite STREQUAL "notification_test.cpp")
            list(APPEND suite_environment
                "DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null"
                "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/dev/null")
        endif()
        set(suite_labels)
        if(suite STREQUAL "style_snapshot_test.cpp")
            set(suite_labels snapshot)
        endif()
        commonqt_add_qt_test(common-qt-${suite_name}
            SOURCES tests/${suite}
            LIBRARIES ${suite_libs}
            ENVIRONMENT "${suite_environment}"
            LABELS "${suite_labels}")
        list(APPEND common_qt_suite_targets common-qt-${suite_name})
        if((suite STREQUAL "proxy_style_test.cpp" OR suite STREQUAL "score_badge_test.cpp")
           AND COMMON_QT_BUILD_STYLE_PLUGIN)
            add_dependencies(common-qt-${suite_name} commonui-style-plugin)
            target_compile_definitions(common-qt-${suite_name} PRIVATE COMMONUI_TEST_STYLE_PLUGIN)
        endif()
    endforeach()

    # Every suite in one build target, so a Makefile compiles the library's tests
    # with a single `cmake --build` (see the `test` target in the Makefile next to
    # this one) instead of one invocation per case.
    add_custom_target(common-qt-tests DEPENDS ${common_qt_suite_targets})
endif()

if(COMMON_QT_BUILD_FUZZERS)
    set(COMMON_QT_FUZZER_NAMES
        text-file-codec
        ini-document
        chromium-bookmarks
        color-utils
        audio-format
        media-chapters
        model-search
        media-filename
    )
    set(COMMON_QT_FUZZER_TARGETS)
    foreach(fuzzer IN LISTS COMMON_QT_FUZZER_NAMES)
        string(REPLACE "-" "_" source_name "${fuzzer}")
        set(target "common-qt-fuzz-${fuzzer}")
        add_executable(${target} "fuzz/${source_name}.cpp")
        common_qt_default_options(${target})
        target_compile_options(${target} PRIVATE
            -fsanitize=fuzzer,address,undefined
            -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
        target_link_libraries(${target} PRIVATE common-qt)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fuzz")
        list(APPEND COMMON_QT_FUZZER_TARGETS ${target})
    endforeach()
    add_custom_target(common-qt-fuzzers DEPENDS ${COMMON_QT_FUZZER_TARGETS})
endif()

if(COMMON_QT_BUILD_PYTHON_BINDINGS)
    add_subdirectory(bindings)
endif()

# The SDK package builds the Qt Widgets bindings and CommonUi QML plugins
# together. The QML project can reuse these CommonQt targets instead of
# configuring and compiling the same libraries in a second CMake tree.
if(COMMON_QT_BUILD_QML_PLUGINS)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common-qt-qml/native"
        "${CMAKE_CURRENT_BINARY_DIR}/common-qt-qml-native")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../common-qt-qml/CommonUi"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/qml")
endif()
