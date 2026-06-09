#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#

# Project setup
cmake_minimum_required (VERSION 3.10)
project (craft)
message(STATUS "The current CMake version is: ${CMAKE_VERSION}")

include(CheckIncludeFile)
include(CheckIncludeFileCXX)
include(CheckCXXSourceCompiles)

#
# In order to add new feature check/option
# 1) Add an option under Options section below
# 2) Add a new file under cmake directory to implement checks
#    and set compiler etc. flags.
# 3) Source the file under Includes section below.
#

#
# Options
#
option(CRAFT_WITH_ASAN "Enable address sanitizer" OFF)
option(CRAFT_WITH_COVERAGE "Build with coverage instrumentation" OFF)
option(CRAFT_WITH_COMPILE_TIME_REPORT "Output compilation time statistics" OFF)
option(CRAFT_WITH_BENCHMARK "Build benchmark binaries (requires google/benchmark)"
  OFF)
# Big tests which take long enough to distract development workflow are
# disabled by default
option(CRAFT_WITH_BIG_TESTS "Enable tests which may take long to execute" OFF)
#
# CMake Includes
#
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(${PROJECT_SOURCE_DIR}/cmake/version.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/compiler.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/warnings.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/asan.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/coverage_report.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/source_location.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/filesystem.cmake)

include(${PROJECT_SOURCE_DIR}/cmake/backtrace.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/boost.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/capnproto.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/benchmark.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/valgrind.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/debug.cmake)
if (EXISTS "${PROJECT_SOURCE_DIR}/packaging/packaging.cmake")
  include(${PROJECT_SOURCE_DIR}/packaging/packaging.cmake)
endif()

# Subdirectories
#
add_subdirectory(craft)
add_subdirectory(mariadb_raft)
if (CRAFT_WITH_BENCHMARK)
  add_subdirectory(bench)
endif()

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "CXX flags: ${CMAKE_CXX_FLAGS}")
