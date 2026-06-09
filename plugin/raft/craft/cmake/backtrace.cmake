#
# Copyright (C) 2025 MariaDB Corp
#
# Check for backtrace support
#
# Sets cache variable CRAFT_HAVE_BACKTRACE to TRUE if the backtrace
# library is found from the system. Otherwise sets CRAFT_HAVE_BACKTRACE
# to FALSE.
#
# If the backtrace library is found, also CRAFT_BACKTRACE_LIBRARIES is
# set.
#

include(CheckIncludeFile)
include(CheckLibraryExists)

# Check for the header file
check_include_file("backtrace.h" HAVE_BACKTRACE_H)

# Check for the library
check_library_exists(backtrace backtrace_full "" HAVE_LIBBACKTRACE)

if(HAVE_BACKTRACE_H AND HAVE_LIBBACKTRACE)
  set(CRAFT_HAVE_BACKTRACE TRUE CACHE INTERNAL "Backtrace support")
  message(STATUS "Found backtrace library: TRUE")
else()
  set(CRAFT_HAVE_BACKTRACE FALSE CACHE INTERNAL "Backtrace support")
  message(STATUS "Found backtrace library: FALSE")
endif()

if(CRAFT_HAVE_BACKTRACE)
  set(CRAFT_BACKTRACE_LIBRARIES backtrace)
endif()
