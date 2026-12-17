# Test-target conventions: Qt Test linkage, CTest registration, the headless
# platform for widget tests, and the optional sanitizer build.
#
# Qt6::Test is linked to test targets only.

include_guard(GLOBAL)

include(CompilerOptions)

set(DOTFILES_TEST_SUPPORT_DIR "${CMAKE_CURRENT_LIST_DIR}/../libs/common-qt/test")
set(DOTFILES_TEST_RUNNER "${CMAKE_CURRENT_LIST_DIR}/../scripts/run-isolated-cpp-test.sh")

# BUILD_TESTING is the standard CTest switch and the only one that decides
# whether a tree contains test executables. include(CTest) defines it (default
# ON) and calls enable_testing() for this directory when it is on. Every test
# target in this repository is created inside `if(BUILD_TESTING)`, so a tree
# configured with -DBUILD_TESTING=OFF cannot compile or link test code -- the
# Makefiles configure exactly that for build/install and turn it back on for
# `make test` (make/superbuild.mk).
#
# Including it here, in the module every app already includes, means the option
# is defined before the first `if(BUILD_TESTING)` runs, standalone builds
# included.
include(CTest)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  if(NOT CMAKE_C_COMPILER_LOADED)
    enable_language(C)
  endif()
  add_library(dotfiles-tsan-clockjoin OBJECT "${CMAKE_CURRENT_LIST_DIR}/tsan_clockjoin.c")
  add_library(dotfiles-tsan-support INTERFACE)
  target_link_libraries(dotfiles-tsan-support INTERFACE $<TARGET_OBJECTS:dotfiles-tsan-clockjoin>)
  target_link_options(dotfiles-tsan-support INTERFACE
      "LINKER:--export-dynamic-symbol=pthread_clockjoin_np")
  link_libraries("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:dotfiles-tsan-support>")
endif()

# Build-only alias for one CTest case:
#
#   dotfiles_test_build_target(<ctest-name> <executable-target>)
#
# The Makefiles' selective targets (`make test-<ctest-name>`, `test-matching`,
# `test-failed`) build exactly the executables they are about to run instead of
# an app's whole test directory, and they only know CTest names. This alias maps
# one to the other without renaming either, and works with every generator
# (`cmake --build --target <ctest-name>-test-build`).
function(dotfiles_attach_test_sandbox target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_attach_test_sandbox: no target '${target}'")
  endif ()
  get_target_property(_sandbox_attached ${target} DOTFILES_TEST_SANDBOX_ATTACHED)
  if (NOT _sandbox_attached)
    target_sources(${target} PRIVATE
        "${DOTFILES_TEST_SUPPORT_DIR}/process_sandbox_main.cpp")
    target_include_directories(${target} PRIVATE "${DOTFILES_TEST_SUPPORT_DIR}")
    set_property(TARGET ${target} PROPERTY DOTFILES_TEST_SANDBOX_ATTACHED TRUE)
  endif ()
endfunction()

function(dotfiles_test_build_target test_name target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR
        "dotfiles_test_build_target(${test_name}): no target '${target}'")
  endif ()
  if (TARGET ${test_name}-test-build)
    message(FATAL_ERROR
        "dotfiles_test_build_target(${test_name}): a test with that name is already registered")
  endif ()
  dotfiles_attach_test_sandbox(${target})
  add_custom_target(${test_name}-test-build DEPENDS ${target})
endfunction()

# Register a native test through a fresh HOME/XDG/TMP sandbox. Compiling the
# bootstrap into the executable also protects direct invocations that bypass
# CTest (for example, running a test binary from a debugger).
function(dotfiles_add_test test_name target)
  if (NOT TARGET ${target})
    message(FATAL_ERROR "dotfiles_add_test(${test_name}): no target '${target}'")
  endif ()
  dotfiles_attach_test_sandbox(${target})
  add_test(NAME ${test_name}
      COMMAND "${DOTFILES_TEST_RUNNER}" "$<TARGET_FILE:${target}>" ${ARGN})
  set_tests_properties(${test_name} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()

#   dotfiles_add_qt_test(<ctest-name>
#       SOURCES a_test.cpp [shared sources...]
#       [LIBRARIES common-qt ...]
#       [INCLUDE_DIRS src tests]
#       [ENVIRONMENT "VAR=value;OTHER=value"]
#       [LABELS "watchlist"]
#       [TIMEOUT 300])
#
# The executable is named after the CTest name. Widget tests default to the
# offscreen platform; pass ENVIRONMENT to extend or replace that.
function(dotfiles_add_qt_test name)
  cmake_parse_arguments(ARG "" "TIMEOUT"
      "SOURCES;LIBRARIES;INCLUDE_DIRS;ENVIRONMENT;LABELS" ${ARGN})

  if (NOT ARG_SOURCES)
    message(FATAL_ERROR "dotfiles_add_qt_test(${name}): SOURCES is required")
  endif ()

  add_executable(${name} ${ARG_SOURCES})
  target_link_libraries(${name} PRIVATE Qt6::Test ${ARG_LIBRARIES})
  dotfiles_default_options(${name})

  if (ARG_INCLUDE_DIRS)
    target_include_directories(${name} PRIVATE ${ARG_INCLUDE_DIRS})
  endif ()

  dotfiles_add_test(${name} ${name})
  dotfiles_test_build_target(${name} ${name})

  if (ARG_ENVIRONMENT)
    set(_environment "${ARG_ENVIRONMENT}")
  else ()
    set(_environment "QT_QPA_PLATFORM=offscreen")
  endif ()
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "${_environment}")

  if (ARG_TIMEOUT)
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
  endif ()
  if (ARG_LABELS)
    set_tests_properties(${name} PROPERTIES LABELS "${ARG_LABELS}")
  endif ()
endfunction()

#   dotfiles_add_gtest(<ctest-name>
#       SOURCES a_test.cpp [shared sources...]
#       [LIBRARIES ...]
#       [INCLUDE_DIRS ...]
#       [ENVIRONMENT "VAR=value;OTHER=value"]
#       [LABELS "domain"]
#       [TIMEOUT 300])
#
# GoogleTest + GoogleMock suite. Both frameworks are kept: Qt Test drives
# widgets (QTest::mouseClick, QSignalSpy, QAbstractItemModelTester) while GTest
# expresses the domain rules, table-driven cases and mock interactions that
# would otherwise need an event loop and a fake subprocess.
#
# GTest is optional at configure time. A workstation without the package still
# configures and builds every other target; only these suites are skipped, and
# the caller is told so rather than silently getting no tests.
function(dotfiles_add_gtest name)
  cmake_parse_arguments(ARG "" "TIMEOUT"
      "SOURCES;LIBRARIES;INCLUDE_DIRS;ENVIRONMENT;LABELS" ${ARGN})

  if (NOT ARG_SOURCES)
    message(FATAL_ERROR "dotfiles_add_gtest(${name}): SOURCES is required")
  endif ()

  add_executable(${name} ${ARG_SOURCES})
  target_link_libraries(${name} PRIVATE GTest::gmock_main ${ARG_LIBRARIES})
  dotfiles_default_options(${name})

  if (ARG_INCLUDE_DIRS)
    target_include_directories(${name} PRIVATE ${ARG_INCLUDE_DIRS})
  endif ()

  # Registered exactly like a Qt Test suite so make/ctest-selection.mk
  # (`make test-<case>`, test-failed, test-matching) needs no special case.
  dotfiles_add_test(${name} ${name})
  dotfiles_test_build_target(${name} ${name})

  if (ARG_ENVIRONMENT)
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${ARG_ENVIRONMENT}")
  endif ()
  if (ARG_TIMEOUT)
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
  endif ()
  if (ARG_LABELS)
    set_tests_properties(${name} PROPERTIES LABELS "${ARG_LABELS}")
  endif ()
endfunction()

# find_package(GTest) for an app's CMakeLists: sets DOTFILES_HAVE_GTEST so the
# caller can decide whether to create its suites.
function(dotfiles_find_gtest)
  find_package(GTest QUIET)
  if (TARGET GTest::gmock_main)
    set(DOTFILES_HAVE_GTEST TRUE PARENT_SCOPE)
  else ()
    set(DOTFILES_HAVE_GTEST FALSE PARENT_SCOPE)
    message(STATUS
        "GoogleTest not found: GTest suites are skipped (install gtest to build them)")
  endif ()
endfunction()

# Diagnostic build: AddressSanitizer plus UndefinedBehaviorSanitizer. These are
# deliberately directory-wide flags -- a sanitizer has to instrument every
# object in the program to report anything useful -- and they are only ever
# enabled by the `asan` configure preset.
option(DOTFILES_ENABLE_SANITIZERS "Instrument the build with ASan and UBSan" OFF)

function(dotfiles_configure_sanitizers)
  if (NOT DOTFILES_ENABLE_SANITIZERS)
    return()
  endif ()
  if (NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(WARNING "Sanitizers requested for ${CMAKE_CXX_COMPILER_ID}; ignoring")
    return()
  endif ()

  set(_flags -fsanitize=address,undefined -fno-omit-frame-pointer
      -fno-sanitize-recover=undefined)
  add_compile_options(${_flags})
  add_link_options(${_flags})
endfunction()

# Apply it at include time. This module is included by the root project and by
# every app, and include_guard(GLOBAL) runs this once in the outermost tree, so
# the directory-scoped flags reach every target below it. Without this call the
# option was defined and never read: the ASan preset configured a tree that
# built exactly the same objects as a normal one, and the sanitizer settings in
# CI had nothing to instrument.
dotfiles_configure_sanitizers()
