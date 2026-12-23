# Shared Qt application conventions.
#
# Everything here is a function: nothing is applied at directory scope, so an
# app that includes this module never changes how a library added later in the
# same build tree is compiled.

include_guard(GLOBAL)

include(CompilerOptions)

# Makes libs/common-qt available as `common-qt` (everything, for tests) and as
# the `common-qt-core`, `common-qt-ui`, `common-qt-code` and `common-qt-media`
# sub-libraries apps should link. Also publishes DOTFILES_COMMON_QT_DIR so
# dotfiles_version_stamp(<target> COMMON_QT_GROUPS ...) can resolve the library.
#
# COMMON_QT_SOURCE_DIR is the supported override for a checkout where the
# library is not a sibling of the app. The relative candidates below only cover
# this repository's own layout (an app beside libs/, or an app inside a nested
# dotfiles checkout); anything else must pass the cache variable explicitly
# instead of relying on a guessed relative path.
function(dotfiles_add_dotfiles_qt)
  if (TARGET dotfiles-qt)
    return()
  endif ()

  set(_candidates
      "${CMAKE_CURRENT_SOURCE_DIR}/../libs/dotfiles-qt"
      "${CMAKE_CURRENT_SOURCE_DIR}/../dotfiles/libs/dotfiles-qt")
  foreach (_candidate IN LISTS _candidates)
    if (EXISTS "${_candidate}/CMakeLists.txt")
      get_filename_component(_resolved "${_candidate}" ABSOLUTE)
      add_subdirectory("${_resolved}" "${CMAKE_BINARY_DIR}/dotfiles-qt")
      return()
    endif ()
  endforeach ()

  message(FATAL_ERROR "dotfiles-qt was not found next to this project.")
endfunction ()

function(dotfiles_add_common_qt)
  cmake_parse_arguments(ARG "MEDIA" "" "" ${ARGN})
  # Publish the resolved library directory for dotfiles_version_stamp(); the
  # superbuild adds libs/common-qt before the apps, so the target branch is the
  # usual one there.
  get_property(_known_dir GLOBAL PROPERTY DOTFILES_COMMON_QT_DIR)
  if (TARGET common-qt)
    if (_known_dir)
      set(DOTFILES_COMMON_QT_DIR "${_known_dir}" PARENT_SCOPE)
    endif ()
    return()
  endif ()

  set(_candidates)
  if (COMMON_QT_SOURCE_DIR)
    list(APPEND _candidates "${COMMON_QT_SOURCE_DIR}")
  endif ()
  list(APPEND _candidates
      "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-qt"
      "${CMAKE_CURRENT_SOURCE_DIR}/../dotfiles/libs/common-qt")

  foreach (_candidate IN LISTS _candidates)
    if (EXISTS "${_candidate}/CMakeLists.txt")
      get_filename_component(_resolved "${_candidate}" ABSOLUTE)
      if(ARG_MEDIA)
        set(COMMON_QT_BUILD_MEDIA ON)
      else()
        set(COMMON_QT_BUILD_MEDIA OFF)
      endif()
      message(STATUS "common-qt: ${_resolved}")
      add_subdirectory("${_resolved}" "${CMAKE_BINARY_DIR}/common-qt")
      set_property(GLOBAL PROPERTY DOTFILES_COMMON_QT_DIR "${_resolved}")
      set(DOTFILES_COMMON_QT_DIR "${_resolved}" PARENT_SCOPE)
      return()
    endif ()
  endforeach ()

  message(FATAL_ERROR
      "common-qt was not found next to this project. Pass "
      "-DCOMMON_QT_SOURCE_DIR=<path to libs/common-qt>.")
endfunction ()

# Makes libs/common-core available as the Qt-free `CommonCore::Core` target.
# It is a sibling of common-qt so std-only consumers do not inherit Qt usage
# requirements from the target itself.
function(dotfiles_add_common_core)
  if (TARGET common-core)
    get_property(_known_dir GLOBAL PROPERTY DOTFILES_COMMON_CORE_DIR)
    if (_known_dir)
      set(DOTFILES_COMMON_CORE_DIR "${_known_dir}" PARENT_SCOPE)
    endif ()
    return()
  endif ()

  set(_candidates
      "${CMAKE_CURRENT_SOURCE_DIR}/../libs/common-core"
      "${CMAKE_CURRENT_SOURCE_DIR}/../dotfiles/libs/common-core")
  foreach (_candidate IN LISTS _candidates)
    if (EXISTS "${_candidate}/CMakeLists.txt")
      get_filename_component(_resolved "${_candidate}" ABSOLUTE)
      add_subdirectory("${_resolved}" "${CMAKE_BINARY_DIR}/common-core")
      set_property(GLOBAL PROPERTY DOTFILES_COMMON_CORE_DIR "${_resolved}")
      set(DOTFILES_COMMON_CORE_DIR "${_resolved}" PARENT_SCOPE)
      return()
    endif ()
  endforeach ()

  message(FATAL_ERROR "common-core was not found next to this project.")
endfunction ()

# add_executable() plus the repository conventions: Qt Widgets linkage, the
# shared warning policy and the optional LTO build.
#
#   dotfiles_add_qt_app(<target>
#       SOURCES a.cpp b.cpp
#       [LIBRARIES common-qt ...]
#       [INCLUDE_DIRS src]
#       [RELEASE_OPTIMIZATION -O2])
function(dotfiles_add_qt_app target)
  cmake_parse_arguments(ARG "" "RELEASE_OPTIMIZATION"
      "SOURCES;LIBRARIES;INCLUDE_DIRS" ${ARGN})

  if (NOT ARG_SOURCES)
    message(FATAL_ERROR "dotfiles_add_qt_app(${target}): SOURCES is required")
  endif ()

  add_executable(${target} ${ARG_SOURCES})
  target_link_libraries(${target} PRIVATE
      Qt6::Core Qt6::Gui Qt6::Widgets ${ARG_LIBRARIES})

  if (ARG_INCLUDE_DIRS)
    target_include_directories(${target} PRIVATE ${ARG_INCLUDE_DIRS})
  endif ()

  dotfiles_default_options(${target})
  dotfiles_optional_lto(${target})

  if (ARG_RELEASE_OPTIMIZATION)
    dotfiles_release_optimization(${target} ${ARG_RELEASE_OPTIMIZATION})
  endif ()
endfunction ()
