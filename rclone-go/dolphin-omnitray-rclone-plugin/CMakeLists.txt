cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
project(dolphin-omnitray-rclone-plugin)

include(FeatureSummary)
include(CTest) # Provides BUILD_TESTING option (default ON)

set(QT_MIN_VERSION "6.5.0")
set(KF6_MIN_VERSION "6.0.0")

find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Core DBus Gui Widgets Network)
find_package(ECM ${KF6_MIN_VERSION} REQUIRED NO_MODULE)

set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH} ${Qt6_DIR} "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include_directories(${CMAKE_CURRENT_BINARY_DIR})

find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS Bookmarks KIO)

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings)

add_definitions(-DQT_NO_URL_CAST_FROM_STRING -DQT_NO_FOREACH -DQT_NO_KEYWORDS)
set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
set(CMAKE_INSTALL_RPATH "")

# ── Overlay icon plugin ──────────────────────────────────────────────────────
set(OVERLAY_PLUGIN overlayiconomnitrayrcloneplugin)
qt_add_resources(PLACES_ICON_RESOURCES placesicons.qrc)
add_library(${OVERLAY_PLUGIN} MODULE
    overlayiconomnitrayrcloneplugin.cpp
    overlaymatcher.cpp
    protectedfolders.cpp
    protectionbadge.cpp
    rclonelinks.cpp
    rootsconfig.cpp
    placesicons.cpp
    ${PLACES_ICON_RESOURCES}
)
target_link_libraries(${OVERLAY_PLUGIN}
    KF6::Bookmarks
    KF6::CoreAddons
    KF6::KIOCore
    KF6::KIOWidgets
    Qt6::Core
    Qt6::DBus
    Qt6::Gui
    Qt6::Widgets
    ${CMAKE_DL_LIBS}
)
install(TARGETS ${OVERLAY_PLUGIN}
        DESTINATION ${KDE_INSTALL_PLUGINDIR}/kf6/overlayicon)

# ── Share-link context-menu plugin ───────────────────────────────────────────
set(LINK_ACTION_PLUGIN rclonelinkactionplugin)
add_library(${LINK_ACTION_PLUGIN} MODULE
    rclonelinkactionplugin.cpp
    protectedfolders.cpp
    rclonelinks.cpp
    rcloneignore.cpp
    rootsconfig.cpp
    overlaymatcher.cpp
    sharelinkdialog.cpp
    rclonehistory.cpp
    recoverhistorydialog.cpp
    rclonetrash.cpp
    trashviewerdialog.cpp
)
target_link_libraries(${LINK_ACTION_PLUGIN}
    KF6::CoreAddons
    KF6::KIOCore
    KF6::KIOWidgets
    Qt6::Core
    Qt6::DBus
    Qt6::Gui
    Qt6::Network
    Qt6::Widgets
)
install(TARGETS ${LINK_ACTION_PLUGIN}
        DESTINATION ${KDE_INSTALL_PLUGINDIR}/kf6/kfileitemaction)

install(FILES
    emblems/omnitray-rclone-emblem-tracked.svg
    emblems/omnitray-rclone-emblem-excluded.svg
    emblems/omnitray-rclone-emblem-conflict.svg
    emblems/omnitray-rclone-emblem-pending.svg
    emblems/omnitray-rclone-emblem-shared.svg
    emblems/omnitray-rclone-emblem-media.svg
    DESTINATION ${KDE_INSTALL_DATADIR}/icons/hicolor/scalable/emblems
)

# ── Unit tests ───────────────────────────────────────────────────────────────
if(BUILD_TESTING)
  find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Test)
  get_filename_component(DOTFILES_APPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
  set(DOTFILES_TEST_SANDBOX_SOURCE
      "${DOTFILES_APPS_ROOT}/libs/common-qt/test/process_sandbox_main.cpp")
  set(DOTFILES_TEST_SANDBOX_INCLUDE
      "${DOTFILES_APPS_ROOT}/libs/common-qt/test")
  set(DOTFILES_TEST_RUNNER
      "${DOTFILES_APPS_ROOT}/scripts/run-isolated-cpp-test.sh")

  add_executable(test_overlaymatcher
      tests/test_overlaymatcher.cpp
      overlaymatcher.cpp
  )
  target_include_directories(test_overlaymatcher PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
  )
  target_link_libraries(test_overlaymatcher
      Qt6::Core
      Qt6::Test
  )
  target_sources(test_overlaymatcher PRIVATE "${DOTFILES_TEST_SANDBOX_SOURCE}")
  target_include_directories(test_overlaymatcher PRIVATE "${DOTFILES_TEST_SANDBOX_INCLUDE}")
  add_test(NAME test_overlaymatcher
      COMMAND "${DOTFILES_TEST_RUNNER}" "$<TARGET_FILE:test_overlaymatcher>")

  add_executable(test_overlayplugin
      tests/test_overlayplugin.cpp
      overlayiconomnitrayrcloneplugin.cpp
      overlaymatcher.cpp
      protectedfolders.cpp
      protectionbadge.cpp
      rclonelinks.cpp
      rootsconfig.cpp
      placesicons.cpp
      ${PLACES_ICON_RESOURCES}
  )
  target_include_directories(test_overlayplugin PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
  )
  target_link_libraries(test_overlayplugin
      KF6::Bookmarks
      KF6::CoreAddons
      KF6::KIOCore
      KF6::KIOFileWidgets
      KF6::KIOWidgets
      Qt6::Core
      Qt6::DBus
      Qt6::Gui
      Qt6::Test
      Qt6::Widgets
      ${CMAKE_DL_LIBS}
  )
  target_sources(test_overlayplugin PRIVATE "${DOTFILES_TEST_SANDBOX_SOURCE}")
  target_include_directories(test_overlayplugin PRIVATE "${DOTFILES_TEST_SANDBOX_INCLUDE}")
  add_test(NAME test_overlayplugin
      COMMAND "${DOTFILES_TEST_RUNNER}" "$<TARGET_FILE:test_overlayplugin>")

  add_executable(test_protectionbadge
      tests/test_protectionbadge.cpp
      protectedfolders.cpp
      protectionbadge.cpp
  )
  target_include_directories(test_protectionbadge PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
  )
  target_link_libraries(test_protectionbadge
      KF6::CoreAddons
      KF6::KIOCore
      Qt6::Core
      Qt6::DBus
      Qt6::Gui
      Qt6::Test
      Qt6::Widgets
      ${CMAKE_DL_LIBS}
  )
  target_sources(test_protectionbadge PRIVATE "${DOTFILES_TEST_SANDBOX_SOURCE}")
  target_include_directories(test_protectionbadge PRIVATE "${DOTFILES_TEST_SANDBOX_INCLUDE}")
  add_test(NAME test_protectionbadge
      COMMAND "${DOTFILES_TEST_RUNNER}" "$<TARGET_FILE:test_protectionbadge>")

  add_executable(test_rclonelinks
      tests/test_rclonelinks.cpp
      rclonelinkactionplugin.cpp
      protectedfolders.cpp
      rclonelinks.cpp
      rcloneignore.cpp
      rootsconfig.cpp
      overlaymatcher.cpp
      sharelinkdialog.cpp
      rclonehistory.cpp
      recoverhistorydialog.cpp
      rclonetrash.cpp
      trashviewerdialog.cpp
  )
  target_include_directories(test_rclonelinks PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
  )
  target_link_libraries(test_rclonelinks
      KF6::CoreAddons
      KF6::KIOCore
      KF6::KIOWidgets
      Qt6::Core
      Qt6::DBus
      Qt6::Gui
      Qt6::Network
      Qt6::Widgets
      Qt6::Test
  )
  target_sources(test_rclonelinks PRIVATE "${DOTFILES_TEST_SANDBOX_SOURCE}")
  target_include_directories(test_rclonelinks PRIVATE "${DOTFILES_TEST_SANDBOX_INCLUDE}")
  add_test(NAME test_rclonelinks
      COMMAND "${DOTFILES_TEST_RUNNER}" "$<TARGET_FILE:test_rclonelinks>")

  set_tests_properties(test_overlaymatcher test_overlayplugin test_protectionbadge test_rclonelinks PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
