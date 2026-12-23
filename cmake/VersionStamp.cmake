# Stamps one content revision per source scope plus the branch into a target,
# for DotfilesQt::buildScopes()/buildBranch() in dotfiles-qt/update_checker.h.
#
# A revision is a git tree id -- the content the next commit would record for
# that path (scripts/git-tree-id.sh) -- so amend, rebase, force-push or building
# before committing cannot make a current build look outdated.
#
# SCOPES are directories relative to the repository root. Every stamp also includes
# dotfiles-qt, which supplies the update checker, and optionally common-qt.
# COMMON_QT_GROUPS names linked common-qt sub-libraries; it is validated, and
# stamps the library tree once because a tree id cannot describe a subset.
#
# The stamp is generated at build time and not configure time: `make app` skips
# configure when its flags are unchanged, so a configure-time stamp would
# describe the previous edit. It is one small translation unit that registers
# the revisions before main(), so an edit recompiles that file and relinks
# instead of rebuilding every source in the target.

include_guard(GLOBAL)

function(dotfiles_version_stamp_git_prefix repo_root apps_root output_variable)
  set(prefix "")
  if(apps_root)
    file(RELATIVE_PATH apps_root_from_repo "${repo_root}" "${apps_root}")
    if(apps_root_from_repo AND NOT apps_root_from_repo STREQUAL ".")
      set(prefix "${apps_root_from_repo}/")
    endif()
  endif()
  set(${output_variable} "${prefix}" PARENT_SCOPE)
endfunction()

function(dotfiles_version_stamp target)
  cmake_parse_arguments(ARG "" "RELEASE_COMPONENT"
      "SCOPES;COMMON_QT_GROUPS;COMMON_CORE_GROUPS" ${ARGN})
  if(NOT ARG_SCOPES AND NOT ARG_COMMON_QT_GROUPS AND NOT ARG_COMMON_CORE_GROUPS)
    return()
  endif()

  set(apps_root "${DOTFILES_APPS_ROOT}")
  if(NOT apps_root)
    get_filename_component(apps_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
  endif()

  set(release_component "")
  set(release_version "")
  if(ARG_RELEASE_COMPONENT)
    set(release_manifest "${apps_root}/release-components.json")
    if(NOT EXISTS "${release_manifest}")
      message(FATAL_ERROR
          "dotfiles_version_stamp(${target}): release manifest is missing: ${release_manifest}")
    endif()
    file(READ "${release_manifest}" release_manifest_json)
    string(JSON component_count ERROR_VARIABLE manifest_error
        LENGTH "${release_manifest_json}" components)
    if(manifest_error)
      message(FATAL_ERROR
          "dotfiles_version_stamp(${target}): could not read release manifest: ${manifest_error}")
    endif()
    if(component_count GREATER 0)
      math(EXPR last_component "${component_count} - 1")
      foreach(index RANGE 0 ${last_component})
        string(JSON candidate_id ERROR_VARIABLE component_error
            GET "${release_manifest_json}" components ${index} id)
        if(NOT component_error AND "${candidate_id}" STREQUAL "${ARG_RELEASE_COMPONENT}")
          string(JSON release_enabled ERROR_VARIABLE release_error
              GET "${release_manifest_json}" components ${index} release)
          string(JSON release_version ERROR_VARIABLE version_error
              GET "${release_manifest_json}" components ${index} version)
          if(release_error OR NOT release_enabled OR version_error)
            message(FATAL_ERROR
                "dotfiles_version_stamp(${target}): ${ARG_RELEASE_COMPONENT} is not a versioned release component")
          endif()
          set(release_component "${ARG_RELEASE_COMPONENT}")
          break()
        endif()
      endforeach()
    endif()
    if(NOT release_component OR NOT release_version MATCHES "^v0\\.0\\.(0|[1-9][0-9]*)$")
      message(FATAL_ERROR
          "dotfiles_version_stamp(${target}): ${ARG_RELEASE_COMPONENT} has no valid manifest version")
    endif()
  endif()

  if(NOT TARGET dotfiles-qt)
    dotfiles_add_dotfiles_qt()
  endif()
  target_link_libraries(${target} PRIVATE dotfiles-qt)

  set(tree_id_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/git-tree-id.sh")
  set(writer "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WriteVersionStamp.cmake")
  set(stamp_source "${CMAKE_CURRENT_BINARY_DIR}/${target}_version_stamp.cpp")

  execute_process(
    COMMAND git rev-parse --show-toplevel
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE repo_root
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE root_rc)

  if(NOT root_rc EQUAL 0)
    if(NOT release_component)
      # A source check needs a git tree. Release builds still stamp their public
      # component/version so the installed app can check GitHub Releases.
      message(STATUS "${target} version stamp: none - not a git work tree")
      return()
    endif()
    set(repo_root "")
    message(STATUS "${target} release version stamp: ${release_component} ${release_version}")
  else()
    message(STATUS "${target} source version stamp: ${repo_root}")
  endif()

  set(git_scopes "")
  if(root_rc EQUAL 0)
    dotfiles_version_stamp_git_prefix("${repo_root}" "${apps_root}" git_scope_prefix)

    foreach(scope IN LISTS ARG_SCOPES)
      list(APPEND git_scopes "${git_scope_prefix}${scope}")
    endforeach()

    list(APPEND git_scopes "${git_scope_prefix}libs/dotfiles-qt")
  endif()

  if(ARG_COMMON_QT_GROUPS)
    if(NOT DOTFILES_COMMON_QT_DIR)
      message(FATAL_ERROR
          "dotfiles_version_stamp(${target}): COMMON_QT_GROUPS needs "
          "dotfiles_add_common_qt() first")
    endif()
    foreach(group IN LISTS ARG_COMMON_QT_GROUPS)
      if(NOT group MATCHES "^(core|ui|code|media)$")
        message(FATAL_ERROR
            "dotfiles_version_stamp(${target}): unknown common-qt group "
            "'${group}' (expected core, ui, code or media)")
      endif()
    endforeach()
    if(root_rc EQUAL 0)
      list(APPEND git_scopes "${git_scope_prefix}libs/common-qt")
    endif()
  endif()

  if(ARG_COMMON_CORE_GROUPS)
    if(NOT DOTFILES_COMMON_CORE_DIR)
      message(FATAL_ERROR
          "dotfiles_version_stamp(${target}): COMMON_CORE_GROUPS needs "
          "dotfiles_add_common_core() first")
    endif()
    foreach(group IN LISTS ARG_COMMON_CORE_GROUPS)
      if(NOT group STREQUAL "core")
        message(FATAL_ERROR
            "dotfiles_version_stamp(${target}): unknown common-core group "
            "'${group}' (expected core)")
      endif()
    endforeach()
    if(root_rc EQUAL 0)
      list(APPEND git_scopes "${git_scope_prefix}libs/common-core")
    endif()
  endif()

  set(watched_files "")
  set(watched_directories "")
  if(git_scopes)
    # GLOB_RECURSE also returns ignored build output and editor files. Apart
    # from making every generated Python cache trigger a reconfigure, those
    # entries can become dangling custom-command prerequisites (for example a
    # compile_commands.json symlink whose target is absent). Ask Git for the
    # files that contribute to the content tree instead: tracked files remain
    # included even when ignored, while untracked non-ignored files are included
    # just as git-tree-id.sh stages them.
    foreach(scope IN LISTS git_scopes)
      set(scope_root "${repo_root}/${scope}")
      if(IS_DIRECTORY "${scope_root}")
        list(APPEND watched_directories "${scope_root}")
      endif()

      execute_process(
        COMMAND git ls-files --cached --others --exclude-standard --full-name -- "${scope}"
        WORKING_DIRECTORY "${repo_root}"
        OUTPUT_VARIABLE scope_files
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE files_rc)
      if(NOT files_rc EQUAL 0)
        message(FATAL_ERROR "${target} version stamp: git ls-files failed for ${scope}")
      endif()

      string(REPLACE "\n" ";" scope_files "${scope_files}")
      foreach(scope_file IN LISTS scope_files)
        if(NOT scope_file)
          continue()
        endif()

        set(absolute_file "${repo_root}/${scope_file}")
        if(EXISTS "${absolute_file}")
          list(APPEND watched_files "${absolute_file}")
        endif()

        # Directory mtimes change when files are added or removed. Watching the
        # parents lets a newly-created non-ignored file trigger the stamp command
        # without asking CMake to glob ignored caches and build trees.
        get_filename_component(parent_dir "${absolute_file}" DIRECTORY)
        while(TRUE)
          string(FIND "${parent_dir}/" "${scope_root}/" parent_scope_prefix)
          if(NOT parent_scope_prefix EQUAL 0)
            break()
          endif()
          if(IS_DIRECTORY "${parent_dir}")
            list(APPEND watched_directories "${parent_dir}")
          endif()
          if(parent_dir STREQUAL scope_root)
            break()
          endif()
          get_filename_component(parent_dir "${parent_dir}" DIRECTORY)
        endwhile()
      endforeach()
    endforeach()
    list(REMOVE_DUPLICATES watched_files)
    list(REMOVE_DUPLICATES watched_directories)
    # A new non-ignored file is not in watched_files until configure runs again.
    # Watching directory mtimes makes CMake refresh the Git-derived file list
    # when entries are added or removed; ignored children do not become inputs.
    if(watched_directories)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${watched_directories})
    endif()
  endif()

  add_custom_command(
    OUTPUT "${stamp_source}"
    COMMAND ${CMAKE_COMMAND}
            "-DREPO_ROOT=${repo_root}"
            "-DSCRIPT=${tree_id_script}"
            "-DSCOPES=${git_scopes}"
            "-DRELEASE_COMPONENT=${release_component}"
            "-DRELEASE_VERSION=${release_version}"
            "-DOUTPUT=${stamp_source}"
            -P "${writer}"
    # The CMakeLists that lists the scopes is a dependency too: Make does not
    # rebuild an output just because a command's arguments changed.
    DEPENDS ${watched_files} ${watched_directories} "${writer}" "${tree_id_script}"
            "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    COMMENT "Stamping ${target} version"
    VERBATIM)

  target_sources(${target} PRIVATE "${stamp_source}")
endfunction()
