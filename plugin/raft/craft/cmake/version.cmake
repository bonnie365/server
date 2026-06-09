# Copyright (C) 2025 MariaDB Corp

# Parse MariaDB Raft version from MARIADB_RAFT_VERSION file
# Read the entire file content into a variable
file(READ "${PROJECT_SOURCE_DIR}/MARIADB_RAFT_VERSION" version_content)

# Check if the file could be read and is not empty
if(NOT version_content)
    message(FATAL_ERROR "Failed to read MARIADB_RAFT_VERSION file or file is empty.")
endif()

string(REGEX MATCH "MARIADB_RAFT_VERSION_MAJOR=([0-9]+)" _ ${version_content})
set(version_major ${CMAKE_MATCH_1})
string(REGEX MATCH "MARIADB_RAFT_VERSION_MINOR=([0-9]+)" _ ${version_content})
set(version_minor ${CMAKE_MATCH_1})
string(REGEX MATCH "MARIADB_RAFT_VERSION_PATCH=([0-9]+)" _ ${version_content})
set(version_patch ${CMAKE_MATCH_1})

# Parse optional MARIADB_RAFT_VERSION_EXTRA
string(REGEX MATCH "MARIADB_RAFT_VERSION_EXTRA=([a-zA-Z0-9_-]+)" _ ${version_content})
if(CMAKE_MATCH_1)
    set(version_extra "${CMAKE_MATCH_1}")
    set(MARIADB_RAFT_VERSION "${version_major}.${version_minor}.${version_patch}-${version_extra}")
else()
    set(MARIADB_RAFT_VERSION "${version_major}.${version_minor}.${version_patch}")
endif()

message(STATUS "Parsed MARIADB_RAFT_VERSION: ${MARIADB_RAFT_VERSION}")
