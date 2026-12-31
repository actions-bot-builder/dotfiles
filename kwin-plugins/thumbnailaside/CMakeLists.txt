cmake_minimum_required(VERSION 3.16)
project(KWinEffectThumbnailAside)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

list(APPEND CMAKE_AUTOMOC_MACRO_NAMES "KWIN_EFFECT_FACTORY")

find_package(Qt6 REQUIRED COMPONENTS Core Gui DBus)
find_package(KF6 REQUIRED COMPONENTS CoreAddons Config GlobalAccel I18n KCMUtils XmlGui)
find_package(KWin REQUIRED)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

# --- Main Effect Plugin ---
set(thumbnailaside_SOURCES
    main.cpp
    thumbnailaside.cpp
    fullscreenpolicy.cpp
    pinnedthumbnaildbus.cpp
    thumbnaillayout.cpp
    windowpickermodel.cpp
    metadata.json    # This embeds the metadata into the .so binary
)

kconfig_add_kcfg_files(thumbnailaside_SOURCES thumbnailasideconfig.kcfgc)

kcoreaddons_add_plugin(thumbnailasidefork
    SOURCES ${thumbnailaside_SOURCES}
    INSTALL_NAMESPACE "kwin/effects/plugins"
)

target_link_libraries(thumbnailasidefork PRIVATE
    KWin::kwin
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::GlobalAccel
    KF6::I18n
)
target_include_directories(thumbnailasidefork PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/common-qt/include"
)

# --- Window Picker QML ---
# The effect loads this scene for every output, so the picker is shown on all
# monitors. The effect locates it through KDE_INSTALL_DATADIR.
set(PINNED_THUMBNAIL_QML_DIR "${KDE_INSTALL_DATADIR}/kwin/effects/thumbnailasidefork/qml")
install(FILES qml/PickerOverlay.qml DESTINATION "${PINNED_THUMBNAIL_QML_DIR}")

# --- Configuration UI ---
set(kwin_thumbnailasidefork_config_SRCS thumbnailaside_config.cpp)
ki18n_wrap_ui(kwin_thumbnailasidefork_config_SRCS thumbnailaside_config.ui)
kconfig_add_kcfg_files(kwin_thumbnailasidefork_config_SRCS thumbnailasideconfig.kcfgc)

kcoreaddons_add_plugin(kwin_thumbnailasidefork_config
    SOURCES ${kwin_thumbnailasidefork_config_SRCS}
    INSTALL_NAMESPACE "kwin/effects/configs"
)

target_link_libraries(kwin_thumbnailasidefork_config PRIVATE
    KF6::KCMUtils
    KF6::CoreAddons
    KF6::ConfigCore
    KF6::ConfigGui
    KF6::GlobalAccel
    KF6::I18n
    KF6::XmlGui
    Qt6::DBus
)

if(BUILD_TESTING)
    add_executable(tst_thumbnaillayout
        tests/tst_thumbnaillayout.cpp
        thumbnaillayout.cpp
    )
    target_link_libraries(tst_thumbnaillayout PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME tst_thumbnaillayout COMMAND tst_thumbnaillayout)

    add_executable(tst_windowpickermodel
        tests/tst_windowpickermodel.cpp
        windowpickermodel.cpp
    )
    target_link_libraries(tst_windowpickermodel PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
    add_test(NAME tst_windowpickermodel COMMAND tst_windowpickermodel)

    add_executable(tst_fullscreenpolicy
        tests/tst_fullscreenpolicy.cpp
        fullscreenpolicy.cpp
    )
    target_link_libraries(tst_fullscreenpolicy PRIVATE Qt6::Core Qt6::Test)
    add_test(NAME tst_fullscreenpolicy COMMAND tst_fullscreenpolicy)

    # Guards the wiring that needs a running compositor to exercise: shortcut
    # registration in the effect, the picker install path, the dismissal
    # contract, and the version of the installed plugin binary.
    add_test(NAME check_effect_contract
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_effect_contract.sh"
            "${CMAKE_CURRENT_SOURCE_DIR}"
    )

    find_program(QMLTESTRUNNER_EXECUTABLE NAMES qmltestrunner6 qmltestrunner)
    if(QMLTESTRUNNER_EXECUTABLE)
        add_test(NAME tst_pickeroverlay
            COMMAND "${QMLTESTRUNNER_EXECUTABLE}"
                -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tests"
        )
        set_tests_properties(tst_pickeroverlay PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endif()
endif()
