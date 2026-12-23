include("${CMAKE_CURRENT_LIST_DIR}/../cmake/PySideBindings.cmake")

set(commonui_libraries common-qt-core common-qt-ui common-qt-code common-qt-media)
set(commonui_generator_includes)
if(TARGET KF6::SyntaxHighlighting)
    get_target_property(syntax_highlighting_includes KF6::SyntaxHighlighting
        INTERFACE_INCLUDE_DIRECTORIES)
    foreach(include_dir IN LISTS syntax_highlighting_includes)
        list(APPEND commonui_generator_includes "-I${include_dir}")
    endforeach()
endif()

set(commonui_inventory_script "${CMAKE_CURRENT_SOURCE_DIR}/binding_inventory.py")
set(commonui_original_typesystem "${CMAKE_CURRENT_SOURCE_DIR}/typesystem_commonui.xml")
set(commonui_inventory "${CMAKE_CURRENT_BINARY_DIR}/binding_inventory.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${commonui_inventory_script}" "${commonui_original_typesystem}")
set(commonui_inventory_options)
if(NOT TARGET KF6::SyntaxHighlighting)
    set(commonui_inventory_options --without-syntax-highlighting)
endif()
execute_process(
    COMMAND "${Python_EXECUTABLE}" "${commonui_inventory_script}"
        "${commonui_original_typesystem}" "${commonui_inventory}" ${commonui_inventory_options}
    COMMAND_ERROR_IS_FATAL ANY
)
include("${commonui_inventory}")

commonqt_add_pyside_module(commonui_widgets
    "${commonui_typesystem}"
    HEADERS ${commonui_headers}
    TYPES ${commonui_types}
    INCLUDES ${commonui_generator_includes}
    LIBRARIES ${commonui_libraries})

# Shiboken can describe the compiled extension much more accurately than a
# hand-maintained .pyi. Generate the stub beside the module so both build-tree
# checks and installed Python packages can use it.
set(commonui_stub "${CMAKE_CURRENT_BINARY_DIR}/commonui_widgets.pyi")
# PEP 517 may install PySide into an isolated site-packages directory. Put its
# bundled Qt libraries before system libraries while Shiboken imports the module.
execute_process(
    COMMAND "${Python_EXECUTABLE}" -c
        "import pathlib, PySide6, shiboken6; pyside = pathlib.Path(PySide6.__file__).resolve().parent; print(':'.join(map(str, (pyside / 'Qt' / 'lib', pyside, pathlib.Path(shiboken6.__file__).resolve().parent))))"
    OUTPUT_VARIABLE commonui_python_library_dirs
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE commonui_python_paths_result
)
if(NOT commonui_python_paths_result EQUAL 0)
    message(FATAL_ERROR "Could not locate the PySide6 and Shiboken6 runtime libraries")
endif()
add_custom_command(OUTPUT "${commonui_stub}"
    COMMAND "${CMAKE_COMMAND}" -E env
        "PYTHONPATH=$<TARGET_FILE_DIR:commonui_widgets>:$ENV{PYTHONPATH}"
        "LD_LIBRARY_PATH=${commonui_python_library_dirs}:$ENV{LD_LIBRARY_PATH}"
        "${Python_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/generate_stubs.py"
        --outpath "${CMAKE_CURRENT_BINARY_DIR}"
        "$<TARGET_FILE:commonui_widgets>"
    DEPENDS commonui_widgets "${CMAKE_CURRENT_SOURCE_DIR}/generate_stubs.py"
    COMMENT "Generating commonui_widgets.pyi with Shiboken"
    VERBATIM
)
add_custom_target(commonui_widgets_stub ALL DEPENDS "${commonui_stub}")
install(FILES
    "${commonui_stub}"
    "${CMAKE_CURRENT_SOURCE_DIR}/py.typed"
    DESTINATION "${COMMON_QT_PYTHON_INSTALL_DIR}"
)

# python_adapters.h declares the only Q_OBJECT the extension needs. Moc it in
# its own object library: turning AUTOMOC on for the extension itself makes
# AUTOMOC look for the Shiboken-generated wrapper headers before the custom
# command has produced them, which breaks a clean build.
add_library(commonui-python-adapters OBJECT python_adapters.h)
set_target_properties(commonui-python-adapters PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)
target_link_libraries(commonui-python-adapters PRIVATE common-qt-code)

target_sources(commonui_widgets PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/python_adapters.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_gallery_support.h"
    $<TARGET_OBJECTS:commonui-python-adapters>)
target_include_directories(commonui_widgets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# A source package can install the Python modules without the repository's
# user-site Make target: the modules land under the configured prefix, and a
# wheel maps that prefix to its root with COMMON_QT_PYTHON_INSTALL_DIR=.
install(TARGETS commonui_widgets
        LIBRARY DESTINATION "${COMMON_QT_PYTHON_INSTALL_DIR}")
install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/python_commonui.py"
        DESTINATION "${COMMON_QT_PYTHON_INSTALL_DIR}"
        RENAME commonui.py)
install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/commonui_plugin.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/commonui_style_contract.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/commonui_tokens.py"
        DESTINATION "${COMMON_QT_PYTHON_INSTALL_DIR}")
if(TARGET commonui-style-plugin)
    install(TARGETS commonui-style-plugin
            LIBRARY DESTINATION "${COMMON_QT_PYTHON_INSTALL_DIR}/qt6/plugins/styles")
endif()

# The shared Python helpers sit next to the compiled module in a build tree too,
# so the run target and the isolated selftest import them without a user install.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/python_commonui.py"
    "${CMAKE_CURRENT_BINARY_DIR}/commonui.py"
    COPYONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/commonui_plugin.py"
    "${CMAKE_CURRENT_BINARY_DIR}/commonui_plugin.py"
    COPYONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/commonui_style_contract.py"
    "${CMAKE_CURRENT_BINARY_DIR}/commonui_style_contract.py"
    COPYONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/commonui_tokens.py"
    "${CMAKE_CURRENT_BINARY_DIR}/commonui_tokens.py"
    COPYONLY)

if(BUILD_TESTING AND COMMON_QT_BUILD_STYLE_PLUGIN)
    set(python_tests "${CMAKE_CURRENT_SOURCE_DIR}/../tests/python")
    if(EXISTS "${python_tests}")
        commonqt_add_pyside_test(common-qt-python-widgets-test
            FILES
                "${python_tests}/test_commonui_widgets.py"
                "${python_tests}/test_commonui_style.py"
                "${python_tests}/test_api_docs.py"
            ENVIRONMENT
                "QT_PLUGIN_PATH=$<TARGET_FILE_DIR:commonui-style-plugin>/.."
                "COMMON_QT_STYLE_PLUGIN_DIR=$<TARGET_FILE_DIR:commonui-style-plugin>"
                "COMMON_QT_TEST_QT_LIB_DIR=$<TARGET_FILE_DIR:Qt6::Core>"
                "PYTHONPATH=$<TARGET_FILE_DIR:commonui_widgets>"
            DEPENDS commonui_widgets commonui-style-plugin)
    endif()
endif()
