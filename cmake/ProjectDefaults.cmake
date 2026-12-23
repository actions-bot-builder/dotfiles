# Shared project conventions for every native C++ app in this repository.
#
# Included first by the root CMakeLists and by each app, so a standalone app
# build and the superbuild configure the same way.

include_guard(GLOBAL)

include(CompilerOptions)

# Opt-in development builds (default off): app chrome appends " (DEVELOPMENT)"
# and installed files are tracked by the Makefile dev manifest. Release and
# CI builds keep this OFF so snapshots and titles never change.
option(DOTFILES_DEV_BUILD "Mark native C++ builds as development builds" OFF)
if(DOTFILES_DEV_BUILD)
  add_compile_definitions(DOTFILES_DEV_BUILD=1)
endif()

set(DOTFILES_CXX_STANDARD 23 CACHE STRING
    "C++ standard for the native application tree (20, 23, or 26)")
set_property(CACHE DOTFILES_CXX_STANDARD PROPERTY STRINGS 20 23 26)
set(CMAKE_CXX_STANDARD "${DOTFILES_CXX_STANDARD}")
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include_directories("${CMAKE_CURRENT_LIST_DIR}/../include")

# Bound Ninja concurrency even when an IDE or a direct `cmake --build` omits a
# job count. Shared with the standalone trees, so the superbuild and every app
# derive one pool from the exported budget (CompileJobPool.cmake).
include(CompileJobPool)

# safe-cxx-std is optional and ships with safec++. When installed, make its
# portable wrappers available to both the Safe C++ checker and ordinary C++
# builds; a checkout without safec++ keeps using its existing include paths.
set(_dotfiles_safe_cxx_std_candidates)
if (DEFINED ENV{SAFEC_HOME} AND NOT "$ENV{SAFEC_HOME}" STREQUAL "")
  list(APPEND _dotfiles_safe_cxx_std_candidates
      "$ENV{SAFEC_HOME}/share/safe-cxx-std")
endif ()
if (DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
  list(APPEND _dotfiles_safe_cxx_std_candidates
      "$ENV{HOME}/.safe-c/share/safe-cxx-std")
endif ()
foreach (_dotfiles_safe_cxx_std_dir IN LISTS _dotfiles_safe_cxx_std_candidates)
  if (EXISTS "${_dotfiles_safe_cxx_std_dir}/safe/result.hpp")
    include_directories(SYSTEM "${_dotfiles_safe_cxx_std_dir}")
    break ()
  endif ()
endforeach ()
unset(_dotfiles_safe_cxx_std_candidates)
unset(_dotfiles_safe_cxx_std_dir)

# An unconfigured build tree used to fall back to CMake's empty build type,
# which means no optimisation at all. Release keeps the previous behaviour of
# the Makefile-driven builds; the CMakePresets entries stay explicit.
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING
      "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)"
      FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
      Debug Release RelWithDebInfo MinSizeRel)
endif ()

# ccache through the compiler launcher. Its directory comes from the
# environment: the Makefiles point CCACHE_DIR at tmpfs for RAM builds
# (make/ram-build.mk) and leave the persistent default alone with RAM_BUILD=0.
option(DOTFILES_USE_CCACHE "Compile through ccache when it is installed" ON)
if (DOTFILES_USE_CCACHE)
  find_program(CCACHE_PROGRAM ccache)
  if (CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
  endif ()
endif ()

# A build can be started from each app tree or by another local task. The
# compiler lock is shared across those build trees so their per-tree job caps
# cannot multiply into a machine-wide memory spike.
include(CppCompileGuard)

# dotfiles_version_stamp(<target> RELEASE_COMPONENT <id> SCOPES ...) stamps
# source revisions plus the published app version used by release builds.
include(VersionStamp)
