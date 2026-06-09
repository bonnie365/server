#
# Copyright (C) 2025 MariaDB Corp
#

add_subdirectory(common)
if (IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/server")
  add_subdirectory(server)
endif()
