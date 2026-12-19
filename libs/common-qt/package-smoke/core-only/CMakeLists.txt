cmake_minimum_required(VERSION 3.20)
project(common-qt-core-package-smoke LANGUAGES CXX)

find_package(CommonQt CONFIG REQUIRED COMPONENTS Core)

add_executable(commonqt-core-package-smoke main.cpp)
target_link_libraries(commonqt-core-package-smoke PRIVATE CommonQt::Core)

enable_testing()
add_test(NAME commonqt-core-package-smoke COMMAND commonqt-core-package-smoke)
