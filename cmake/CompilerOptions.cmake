# Target-scoped warning and optimisation policy.
#
# Nothing in this repository calls the directory-scoped add_compile_options()
# any more. Options added at directory scope leak into every target created
# afterwards in the same tree -- including libs/common-qt when an application
# is configured as the top-level project -- so the same library ended up
# compiled with different optimisation levels, and with -DNDEBUG even in test
# targets. These helpers take the target they configure instead.

include_guard(GLOBAL)

# -pipe, -Wall and -Wextra are GCC/Clang flags. Other toolchains keep their own
# defaults rather than receiving flags they do not understand.
#
# DOTFILES_BASIC_CHECKS trims the warning surface to -Wall. The editor database
# is configured with it ON (.vscode/tasks.json), so clangd reports the basics
# instead of re-running -Wextra's analyses over every file it parses; an app
# build never sets it and keeps the full surface.
option(DOTFILES_BASIC_CHECKS "Compile with -Wall only" OFF)
option(DOTFILES_ENABLE_UNSAFE_BUFFER_WARNINGS
    "Enable Clang's experimental -Wunsafe-buffer-usage diagnostics" OFF)

# Debug information for the RelWithDebInfo trees (make test-cpp-asan/tsan, the
# fuzzers). What those trees need from -g is a file name and a line number in a
# sanitizer report, not the variable and type tables that make up nine tenths of
# a DWARF section. Measured on mymedia's heaviest translation unit: 0.7 MB of
# object code, 7.1 MB with -g, 1.7 MB with line tables only -- and the trimmed
# compile is no slower. Those trees live in RAM, so the saving is memory, not
# disk. Release builds carry no -g at all and are untouched.
#
# Debug is deliberately different: `Debug` exists for an interactive debugger
# (the IDE tree and the `dev` preset), where the variable and type tables are the
# point. It is never what an install or a RAM test matrix builds, so its full -g
# costs nobody anything. Do not add an explicit -g to a diagnostic target that
# already calls dotfiles_default_options(): a later -g on the target's own option
# list would silently override the line-table flag here.
#
# -g1 is GCC's spelling, -gline-tables-only is Clang's; both still symbolise
# backtraces. Placed after CMake's own -g (a target option follows the
# CMAKE_CXX_FLAGS_<CONFIG> flags), so it overrides it.
function(dotfiles_line_table_debug_info target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_line_table_debug_info: no such target '${target}'")
  endif ()

  if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_flag -gline-tables-only)
  elseif (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(_flag -g1)
  else ()
    return()
  endif ()

  target_compile_options(${target} PRIVATE $<$<CONFIG:RelWithDebInfo>:${_flag}>)
endfunction()

# There is deliberately no precompiled header here. Every target in the tree
# links a different combination of Qt modules and carries different defines, so
# CMake cannot share one precompiled image (REUSE_FROM), and each target would
# pay for its own -- hundreds of megabytes in tmpfs and in ccache for a parse
# Qt already caches well. Repeated includes are collapsed with the umbrella
# headers in libs/common-qt/include/common-qt/{prelude,widgets}.h instead: those
# are ordinary headers, so a file that includes one still compiles on its own.
function(dotfiles_default_options target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_default_options: no such target '${target}'")
  endif ()

  if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    if (DOTFILES_BASIC_CHECKS)
      target_compile_options(${target} PRIVATE -pipe -Wall)
    else ()
      target_compile_options(${target} PRIVATE -pipe -Wall -Wextra)
    endif ()
  endif ()

  # Clang's permissive lifetime analysis reports high-confidence temporal
  # safety issues without changing generated code or making diagnostics fatal.
  # Keep contract validation enabled so future lifetime annotations are checked
  # as they are introduced; strict and experimental analyses remain opt-in.
  if (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
      CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 23)
    target_compile_options(${target} PRIVATE
      -Wlifetime-safety-permissive
      -Wlifetime-safety-validations
    )
  endif ()

  if (DOTFILES_ENABLE_UNSAFE_BUFFER_WARNINGS AND
      CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
      CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16)
    target_compile_options(${target} PRIVATE -Wunsafe-buffer-usage)
  endif ()

  # libstdc++ uses this macro to turn on library precondition checks in
  # optimized builds too. libc++ ignores it, so it remains harmless when Clang
  # is configured with a different standard library.
  if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_definitions(${target} PRIVATE
      $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:_GLIBCXX_ASSERTIONS>
    )
  endif ()

  dotfiles_line_table_debug_info(${target})
endfunction()

# -Wsfinae-incomplete started firing in GCC 15 on some Qt template code.
# Silencing it is a compiler-specific detail, not a project-wide policy.
function(dotfiles_allow_sfinae_incomplete target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_allow_sfinae_incomplete: no such target '${target}'")
  endif ()

  if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${target} PRIVATE -Wno-sfinae-incomplete)
  endif ()
endfunction()

# Optimisation for Release builds only. Debug and test configurations keep the
# default -O0 so assertions and debug info stay intact; notably, mymedia opts
# down to -O2 here because its template-heavy sources are the slowest and most
# memory-hungry translation units in the repository.
function(dotfiles_release_optimization target level)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_release_optimization: no such target '${target}'")
  endif ()

  if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:${level}>)
  endif ()
endfunction()

# LTO is opt-in (see the release-lto configure preset) because it trades
# build time and memory for codegen quality and has to be measured per app.
function(dotfiles_optional_lto target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_optional_lto: no such target '${target}'")
  endif ()

  if (DOTFILES_ENABLE_LTO)
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  endif ()
endfunction()
