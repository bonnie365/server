#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#

#
# Check if an implementation of source location is available.
# Exports
#
# HAVE_EXPERIMENTAL_SOURCE_LOCATION if TR1 experimental source location
# is available.
# HAVE_SOURCE_LOCATION if standard is C++17.
#

if (CMAKE_CXX_STANDARD AND CMAKE_CXX_STANDARD STREQUAL "17")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DHAVE_SOURCE_LOCATION")
  return()
endif()

check_cxx_source_compiles(
  "#include <experimental/source_location>
  int main() { }"
  HAVE_EXPERIMENTAL_SOURCE_LOCATION)
if (HAVE_EXPERIMENTAL_SOURCE_LOCATION)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DHAVE_EXPERIMENTAL_SOURCE_LOCATION")
  return()
endif()

message(FATAL_ERROR "No source_location implementation available.")

