# Limit C++ compiler processes across every build tree for this checkout/user.
# Ninja job pools and Make job counts are local to one build, so parallel builds
# from separate app trees can otherwise exceed the machine's memory budget.
# The launcher shares two lock slots across every build tree, matching the
# default Make and Ninja job limits.
include_guard(GLOBAL)

option(DOTFILES_CXX_GLOBAL_COMPILE_LOCK
    "Limit concurrent C++ compiler processes across this user's build trees" ON)

if (DOTFILES_CXX_GLOBAL_COMPILE_LOCK)
  set(_dotfiles_cxx_compile_guard
      "${CMAKE_CURRENT_LIST_DIR}/../scripts/cxx-compile-guard.sh")
  if (NOT EXISTS "${_dotfiles_cxx_compile_guard}")
    message(FATAL_ERROR "Missing C++ compile guard: ${_dotfiles_cxx_compile_guard}")
  endif ()

  if (CMAKE_CXX_COMPILER_LAUNCHER)
    list(PREPEND CMAKE_CXX_COMPILER_LAUNCHER "${_dotfiles_cxx_compile_guard}")
  else ()
    set(CMAKE_CXX_COMPILER_LAUNCHER "${_dotfiles_cxx_compile_guard}")
  endif ()
endif ()
