# PySide6/Shiboken6 binding helpers owned by this source package.

find_package(Python 3 REQUIRED COMPONENTS Interpreter Development.Module)

# Arch ships qt6-base, pyside6 and shiboken6 in lockstep, but a distro can hold
# PySide6 at an older patch than Qt (6.8.2 vs 6.8.3). Requiring only the same
# major.minor keeps those packagers working; the strict switch restores the
# exact-match check for stacks that need it.
option(COMMON_QT_STRICT_BINDING_VERSION
    "Require PySide6/Shiboken6 to match Qt's exact patch version" OFF)
if(COMMON_QT_STRICT_BINDING_VERSION)
    set(common_qt_binding_version "${Qt6_VERSION}")
else()
    set(common_qt_binding_version "${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR}")
endif()

execute_process(
    COMMAND "${Python_EXECUTABLE}" -c
        "import PySide6, shiboken6, shiboken6_generator; print(';'.join((PySide6.__version__, shiboken6.__version__, shiboken6_generator.__version__)))"
    OUTPUT_VARIABLE common_qt_python_binding_versions
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE common_qt_python_binding_versions_result
)
if(NOT common_qt_python_binding_versions_result EQUAL 0)
    message(FATAL_ERROR
        "Python bindings require system PySide6, Shiboken6, and shiboken6-generator packages matching Qt ${Qt6_VERSION}")
endif()
list(GET common_qt_python_binding_versions 0 common_qt_pyside_version)
list(GET common_qt_python_binding_versions 1 common_qt_shiboken_version)
list(GET common_qt_python_binding_versions 2 common_qt_generator_version)
foreach(binding_package IN ITEMS PySide6 Shiboken6 shiboken6-generator)
    if(binding_package STREQUAL "PySide6")
        set(binding_package_version "${common_qt_pyside_version}")
    elseif(binding_package STREQUAL "Shiboken6")
        set(binding_package_version "${common_qt_shiboken_version}")
    else()
        set(binding_package_version "${common_qt_generator_version}")
    endif()
    if(COMMON_QT_STRICT_BINDING_VERSION)
        set(binding_package_match "${binding_package_version}")
    else()
        # CMake does not pad missing version components, so trim the package
        # version to major.minor before comparing it with 6.12.
        string(REGEX MATCH "^[0-9]+\\.[0-9]+" binding_package_match
            "${binding_package_version}")
    endif()
    if(NOT binding_package_match VERSION_EQUAL common_qt_binding_version)
        message(FATAL_ERROR
            "Python bindings need Qt, PySide6, Shiboken6, and shiboken6-generator at ${common_qt_binding_version}; ${binding_package} is ${binding_package_version}. Install the matching distro packages, or set COMMON_QT_STRICT_BINDING_VERSION=ON for an exact patch match.")
    endif()
endforeach()

# Some distro generator packages keep their CMake config beside the Python
# module. Resolve that location with the same interpreter used for bindings.
if(NOT Shiboken6Tools_DIR)
    execute_process(
        COMMAND "${Python_EXECUTABLE}" -c
            "import importlib.util, pathlib; spec = importlib.util.find_spec('shiboken6_generator'); print(pathlib.Path(spec.origin).resolve().parent / 'lib/cmake/Shiboken6Tools' if spec else '')"
        OUTPUT_VARIABLE shiboken6_tools_cmake_dir
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE shiboken6_tools_lookup_result
    )
    if(shiboken6_tools_lookup_result EQUAL 0 AND EXISTS "${shiboken6_tools_cmake_dir}/Shiboken6ToolsConfig.cmake")
        set(Shiboken6Tools_DIR "${shiboken6_tools_cmake_dir}")
    endif()
endif()

if(COMMON_QT_STRICT_BINDING_VERSION)
    find_package(Shiboken6Tools ${Qt6_VERSION} EXACT CONFIG REQUIRED)
    find_package(Shiboken6 ${Qt6_VERSION} EXACT CONFIG REQUIRED)
    find_package(PySide6 ${Qt6_VERSION} EXACT CONFIG REQUIRED)
else()
    find_package(Shiboken6Tools ${common_qt_binding_version} CONFIG REQUIRED)
    find_package(Shiboken6 ${common_qt_binding_version} CONFIG REQUIRED)
    find_package(PySide6 ${common_qt_binding_version} CONFIG REQUIRED)
endif()

function(commonqt_add_pyside_module target typesystem)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "" "HEADERS;TYPES;INCLUDES;LIBRARIES")
    set(wrapper_dir "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    set(wrappers "${wrapper_dir}/${target}_module_wrapper.cpp")
    set(wrapper_headers "${wrapper_dir}/${target}_python.h")
    foreach(type IN LISTS ARG_TYPES)
        list(APPEND wrappers "${wrapper_dir}/${type}_wrapper.cpp")
        list(APPEND wrapper_headers "${wrapper_dir}/${type}_wrapper.h")
    endforeach()

    get_target_property(pyside_includes PySide6::pyside6 INTERFACE_INCLUDE_DIRECTORIES)
    set(qt_includes "")
    set(pyside_module_includes "")
    foreach(module Core Gui Widgets)
        get_target_property(module_includes Qt6::${module} INTERFACE_INCLUDE_DIRECTORIES)
        foreach(include_dir IN LISTS module_includes)
            list(APPEND qt_includes "-I${include_dir}")
        endforeach()
        foreach(include_dir IN LISTS pyside_includes)
            list(APPEND pyside_module_includes "${include_dir}/Qt${module}")
        endforeach()
    endforeach()
    list(REMOVE_DUPLICATES qt_includes)
    file(GLOB pyside_typesystems CONFIGURE_DEPENDS "${PYSIDE_TYPESYSTEMS}/typesystem_*.xml")

    add_custom_command(
        OUTPUT ${wrappers}
        BYPRODUCTS ${wrapper_headers}
        COMMAND Shiboken6::shiboken6
            --generator-set=shiboken
            --language-level=c++20
            --enable-parent-ctor-heuristic
            --enable-pyside-extensions
            --avoid-protected-hack
            --compiler-path=${CMAKE_CXX_COMPILER}
            --output-directory=${CMAKE_CURRENT_BINARY_DIR}
            ${qt_includes}
            -I${CMAKE_CURRENT_SOURCE_DIR}/../include
            -I${CMAKE_CURRENT_SOURCE_DIR}
            ${ARG_INCLUDES}
            -T${PYSIDE_TYPESYSTEMS}
            ${ARG_HEADERS} "${typesystem}"
        DEPENDS Shiboken6::shiboken6 ${ARG_HEADERS} "${typesystem}" ${pyside_typesystems}
        VERBATIM
    )

    Python_add_library(${target} MODULE WITH_SOABI ${wrappers})
    set_target_properties(${target} PROPERTIES AUTOMOC OFF AUTOUIC OFF)
    target_include_directories(${target} SYSTEM PRIVATE ${pyside_module_includes})
    target_link_libraries(${target} PRIVATE
        ${ARG_LIBRARIES} Shiboken6::libshiboken PySide6::pyside6)
endfunction()

function(commonqt_add_pyside_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "FILES;ENVIRONMENT;DEPENDS")
    add_test(NAME ${name}
        COMMAND "${Python_EXECUTABLE}" -s -m pytest -q ${ARG_FILES})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1;QT_SCREEN_SCALE_FACTORS=;QT_FONT_DPI=96;QT_STYLE_OVERRIDE=;QT_QPA_PLATFORMTHEME=;PYTEST_DISABLE_PLUGIN_AUTOLOAD=1;${ARG_ENVIRONMENT}"
        LABELS python
        TIMEOUT 300)
    add_custom_target(${name}-test-build DEPENDS ${ARG_DEPENDS})
endfunction()
