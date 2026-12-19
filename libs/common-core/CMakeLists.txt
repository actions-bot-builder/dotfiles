cmake_minimum_required(VERSION 3.20)
project(common-core LANGUAGES CXX)
include(CTest)

add_library(common-core STATIC
    src/audio/peak_pyramid.cpp
    src/audio/stereo_equalizer.cpp
)
add_library(CommonCore::Core ALIAS common-core)
target_include_directories(common-core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_features(common-core PUBLIC cxx_std_23)
set_target_properties(common-core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(common-core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(common-core-tests tests/audio_core_test.cpp)
    target_link_libraries(common-core-tests PRIVATE common-core)
    set_target_properties(common-core-tests PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    add_test(NAME common-core-audio COMMAND common-core-tests)
    add_custom_target(common-core-audio-test-build DEPENDS common-core-tests)
endif()
