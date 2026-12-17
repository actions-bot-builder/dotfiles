find_package(Python 3 REQUIRED COMPONENTS Interpreter Development.Module)

# The PyPI generator wheel keeps its CMake package beside its Python module.
# Resolve that location with the same Python selected for the bindings; system
# packages remain discoverable through CMake's standard search paths.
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

find_package(Shiboken6Tools ${Qt6_VERSION} EXACT CONFIG REQUIRED)
find_package(Shiboken6 ${Qt6_VERSION} EXACT CONFIG REQUIRED)
find_package(PySide6 ${Qt6_VERSION} EXACT CONFIG REQUIRED)

function(dotfiles_add_pyside_module target typesystem)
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

function(dotfiles_add_pyside_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "FILES;ENVIRONMENT;DEPENDS")
    add_test(NAME ${name}
        COMMAND "${DOTFILES_TEST_RUNNER}" "${Python_EXECUTABLE}" -s -m pytest -q ${ARG_FILES})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1;QT_SCREEN_SCALE_FACTORS=;QT_FONT_DPI=96;QT_STYLE_OVERRIDE=;QT_QPA_PLATFORMTHEME=;PYTEST_DISABLE_PLUGIN_AUTOLOAD=1;${ARG_ENVIRONMENT}"
        LABELS python
        TIMEOUT 300)
    add_custom_target(${name}-test-build DEPENDS ${ARG_DEPENDS})
endfunction()
