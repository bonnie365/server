#
# Copyright (C) 2025 MariaDB Corp
#
# MariaDB Raft common components
#

add_subdirectory(protocol)
add_library(mraft_common_headers INTERFACE)
target_include_directories(mraft_common_headers INTERFACE
                           ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_subdirectory(src)
add_subdirectory(test)
