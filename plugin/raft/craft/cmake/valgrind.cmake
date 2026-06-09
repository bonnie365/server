#
#  Copyright (C) 2020 Codership Oy <info@codership.com>
#

# Enable tests, run tests under valgrind with
# ctest -D ExperimentalMemCheck
find_program(CTEST_MEMORYCHECK_COMMAND valgrind)
set(MEMORYCHECK_COMMAND_OPTIONS "--trace-children=yes --leak-check=full")
include(CTest)
enable_testing()

