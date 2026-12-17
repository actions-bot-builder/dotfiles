include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/VersionStamp.cmake")

dotfiles_version_stamp_git_prefix("/checkout/apps" "/checkout/apps" prefix)
if(NOT prefix STREQUAL "")
  message(FATAL_ERROR "flattened apps root produced Git prefix '${prefix}'")
endif()

dotfiles_version_stamp_git_prefix("/checkout" "/checkout/apps" prefix)
if(NOT prefix STREQUAL "apps/")
  message(FATAL_ERROR "nested apps root produced Git prefix '${prefix}', expected 'apps/'")
endif()
