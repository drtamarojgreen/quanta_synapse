cmake_minimum_required(VERSION 3.20)
project({{project}} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option({{PROJECT}}_COVERAGE "Instrument the build for gcov/lcov coverage" OFF)

# Production code lives in a library so tests link against exactly what ships.
add_library({{project}}_core src/calculator.cpp)
target_include_directories({{project}}_core PUBLIC src)
target_compile_options({{project}}_core PRIVATE -Wall -Wextra -Wpedantic)
if({{PROJECT}}_COVERAGE)
  target_compile_options({{project}}_core PUBLIC --coverage -O0)
  target_link_options({{project}}_core PUBLIC --coverage)
endif()

# Catch2 v3: unit tests (TEST_CASE) and BDD-style scenarios (SCENARIO/GIVEN/WHEN/THEN).
# Pinned to a release tag; FetchContent downloads it at configure time.
include(FetchContent)
FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.7.1
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(Catch2)

enable_testing()
include(Catch)

add_executable(unit_tests tests/unit/test_calculator.cpp)
target_link_libraries(unit_tests PRIVATE {{project}}_core Catch2::Catch2WithMain)
target_include_directories(unit_tests PRIVATE tests/support)
catch_discover_tests(unit_tests TEST_PREFIX "unit:")

add_executable(bdd_tests tests/bdd/calculator_scenarios.cpp)
target_link_libraries(bdd_tests PRIVATE {{project}}_core Catch2::Catch2WithMain)
catch_discover_tests(bdd_tests TEST_PREFIX "bdd:")
