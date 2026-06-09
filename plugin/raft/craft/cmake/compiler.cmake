#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#

include(CheckCXXCompilerFlag)

# Set here only minimal CMAKE_CXX_FLAGS needed for the project. The
# full set of compiler warnings is set in warnings.cmake.
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g")

# Enable SSE4.2 if supported by the compiler
check_cxx_compiler_flag("-msse4.2" CRAFT_HAVE_SSE42)
if (CRAFT_HAVE_SSE42)
  message(STATUS "Enabling SSE4.2 support")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -msse4.2")
  add_compile_definitions(CRAFT_HAVE_SSE42)
endif()



if (CRAFT_WITH_COMPILE_TIME_REPORT)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ftime-report")
endif()
