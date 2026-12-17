# Bound C++ compile concurrency for one build tree.
#
# Every entry point that compiles C++ includes this: the apps superbuild and
# each standalone app through ProjectDefaults.cmake, plus the two trees with
# their own top-level CMakeLists -- libs/common-qt (which the superbuild also
# adds as a subdirectory) and libs/common-qt-qml/native. include_guard(GLOBAL)
# makes the nested include a no-op, so a subproject can never overwrite the
# pool its parent configured.
#
# The Makefiles export the memory-budgeted slot count as
# DOTFILES_CXX_MAX_COMPILE_JOBS (apps/scripts/build-memory-budget.sh), so the
# pool follows the budget the compilers and the build slice already share.
# Without that export it follows the core count, and the compiler launcher
# (CppCompileGuard.cmake) still bounds the machine-wide total.
include_guard(GLOBAL)

include(ProcessorCount)
ProcessorCount(_dotfiles_compile_cores)
if (_dotfiles_compile_cores LESS 1)
  set(_dotfiles_compile_cores 1)
endif ()

set(DOTFILES_CXX_COMPILE_JOBS ${_dotfiles_compile_cores} CACHE STRING
    "Maximum concurrent C++ compile jobs in Ninja builds")

# A tree configured while the budget was smaller keeps its cached pool, and a
# pool of two throttles the build no matter what --parallel says. The exported
# count is live (already bounded by the memory budget and the core count), so it
# replaces a stale cached pool whenever the two disagree.
set(_dotfiles_env_compile_jobs "$ENV{DOTFILES_CXX_MAX_COMPILE_JOBS}")
if (NOT _dotfiles_env_compile_jobs MATCHES "^[0-9]+$" OR
    _dotfiles_env_compile_jobs LESS 1)
  set(_dotfiles_env_compile_jobs "")
endif ()
if (_dotfiles_env_compile_jobs)
  if (NOT "${DOTFILES_CXX_COMPILE_JOBS}" STREQUAL "${_dotfiles_env_compile_jobs}")
    set(DOTFILES_CXX_COMPILE_JOBS ${_dotfiles_env_compile_jobs} CACHE STRING
        "Maximum concurrent C++ compile jobs in Ninja builds" FORCE)
  endif ()
elseif (DOTFILES_CXX_COMPILE_JOBS GREATER _dotfiles_compile_cores)
  message(STATUS "Capping DOTFILES_CXX_COMPILE_JOBS at ${_dotfiles_compile_cores} (core count)")
  set(DOTFILES_CXX_COMPILE_JOBS ${_dotfiles_compile_cores} CACHE STRING
      "Maximum concurrent C++ compile jobs in Ninja builds" FORCE)
elseif (DOTFILES_CXX_COMPILE_JOBS LESS 1)
  set(DOTFILES_CXX_COMPILE_JOBS 1 CACHE STRING
      "Maximum concurrent C++ compile jobs in Ninja builds" FORCE)
endif ()

if (CMAKE_GENERATOR MATCHES "Ninja")
  set_property(GLOBAL PROPERTY JOB_POOLS
      dotfiles_compile=${DOTFILES_CXX_COMPILE_JOBS}
      dotfiles_link=1)
  set(CMAKE_JOB_POOL_COMPILE dotfiles_compile)
  set(CMAKE_JOB_POOL_LINK dotfiles_link)
endif ()

unset(_dotfiles_env_compile_jobs)
