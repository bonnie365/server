#
# Copyright (C) 2021-2022 Codership Oy <info@codership.com>
# Copyright (C) 2025 MariaDB Corp
#

IF (NOT DEFINED PLUGIN_RAFT OR PLUGIN_RAFT STREQUAL "NO")
  ADD_FEATURE_INFO(RAFT "OFF" "RAFT Plugin")
  RETURN()
ENDIF()

# Only Linux is supported so far
IF (NOT CMAKE_SYSTEM_NAME MATCHES "Linux")
  MESSAGE(STATUS "Skipping RAFT plugin: unsupported OS ${CMAKE_SYSTEM_NAME}")
  ADD_FEATURE_INFO(RAFT "OFF" "RAFT Plugin")
  RETURN()
ENDIF()

# Allow specifying an external craft directory
SET(RAFT_CRAFT "" CACHE PATH "Path to external craft directory")

IF (RAFT_CRAFT)
  IF (NOT EXISTS "${RAFT_CRAFT}/CMakeLists.txt")
    MESSAGE(FATAL_ERROR "RAFT_CRAFT is set to '${RAFT_CRAFT}', but it does not contain a CMakeLists.txt file.")
  ENDIF()
  ADD_SUBDIRECTORY(${RAFT_CRAFT} ${CMAKE_CURRENT_BINARY_DIR}/craft)
ELSE()
  INCLUDE(craft/cmake/capnproto.cmake)
  ADD_SUBDIRECTORY(craft)
ENDIF()

# Record the resolved CapnProto version so it can be listed in the generated
# SBOM (see cmake/generate_sbom.cmake). CapnProto_VERSION is set by
# find_package(CapnProto); CRAFT_CAPNP_VERSION is the version craft downloads
# and bundles when no system CapnProto is available.
IF (CapnProto_VERSION)
  SET(RAFT_CAPNP_VERSION "${CapnProto_VERSION}" CACHE INTERNAL
    "CapnProto version linked into the Raft plugin")
ELSEIF (CRAFT_CAPNP_VERSION)
  SET(RAFT_CAPNP_VERSION "${CRAFT_CAPNP_VERSION}" CACHE INTERNAL
    "CapnProto version linked into the Raft plugin")
ENDIF()

IF (SSL_DEFINES)
  ADD_DEFINITIONS(${SSL_DEFINES})
ENDIF()

# RAFT plugin version. The plugin version is tied to the vendored craft
# library's MARIADB_RAFT_VERSION (refreshed by scripts/extract-craft.sh when
# craft is re-vendored), so the plugin, the linked craft library and the
# external mariadb-raft server all share one version. The file is parsed here to
# generate raft_version.h (consumed by raft.cc) and installed alongside the
# server, so the matching external mariadb-raft build can be selected from the
# version without starting the server.
IF (RAFT_CRAFT)
  SET(MARIADB_RAFT_VERSION_FILE "${RAFT_CRAFT}/MARIADB_RAFT_VERSION")
ELSE()
  SET(MARIADB_RAFT_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/craft/MARIADB_RAFT_VERSION")
ENDIF()
FILE(READ "${MARIADB_RAFT_VERSION_FILE}" raft_version_content)
IF (NOT raft_version_content)
  MESSAGE(FATAL_ERROR "Failed to read ${MARIADB_RAFT_VERSION_FILE} or file is empty.")
ENDIF()
# Re-run CMake if the version file changes.
SET_PROPERTY(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MARIADB_RAFT_VERSION_FILE}")

STRING(REGEX MATCH "MARIADB_RAFT_VERSION_MAJOR=([0-9]+)" _ "${raft_version_content}")
SET(RAFT_PLUGIN_VERSION_MAJOR "${CMAKE_MATCH_1}")
STRING(REGEX MATCH "MARIADB_RAFT_VERSION_MINOR=([0-9]+)" _ "${raft_version_content}")
SET(RAFT_PLUGIN_VERSION_MINOR "${CMAKE_MATCH_1}")
STRING(REGEX MATCH "MARIADB_RAFT_VERSION_PATCH=([0-9]+)" _ "${raft_version_content}")
SET(RAFT_PLUGIN_VERSION_PATCH "${CMAKE_MATCH_1}")
IF (RAFT_PLUGIN_VERSION_MAJOR STREQUAL "" OR
    RAFT_PLUGIN_VERSION_MINOR STREQUAL "" OR
    RAFT_PLUGIN_VERSION_PATCH STREQUAL "")
  MESSAGE(FATAL_ERROR "Could not parse MAJOR/MINOR/PATCH from ${MARIADB_RAFT_VERSION_FILE}")
ENDIF()
MESSAGE(STATUS "RAFT plugin version: "
  "${RAFT_PLUGIN_VERSION_MAJOR}.${RAFT_PLUGIN_VERSION_MINOR}.${RAFT_PLUGIN_VERSION_PATCH}")

# Source revision of the vendored craft library (see raft.cc). Vendored:
# plugin/raft/CRAFT_VERSION, a sibling of craft/, written by extract-craft.sh.
# External RAFT_CRAFT checkout: its own GIT_COMMIT file or git HEAD.
IF (RAFT_CRAFT)
  IF (EXISTS "${RAFT_CRAFT}/GIT_COMMIT")
    FILE(READ "${RAFT_CRAFT}/GIT_COMMIT" RAFT_SOURCE_REVISION)
    STRING(STRIP "${RAFT_SOURCE_REVISION}" RAFT_SOURCE_REVISION)
    SET_PROPERTY(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RAFT_CRAFT}/GIT_COMMIT")
  ELSEIF (GIT_EXECUTABLE AND EXISTS "${RAFT_CRAFT}/.git")
    EXECUTE_PROCESS(
      COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
      WORKING_DIRECTORY "${RAFT_CRAFT}"
      OUTPUT_VARIABLE RAFT_SOURCE_REVISION
      OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE RAFT_SOURCE_REVISION_RESULT)
    IF (NOT RAFT_SOURCE_REVISION_RESULT EQUAL 0)
      SET(RAFT_SOURCE_REVISION "unknown")
    ENDIF()
  ELSE()
    SET(RAFT_SOURCE_REVISION "unknown")
  ENDIF()
ELSE()
  SET(CRAFT_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/CRAFT_VERSION")
  IF (EXISTS "${CRAFT_VERSION_FILE}")
    FILE(READ "${CRAFT_VERSION_FILE}" RAFT_SOURCE_REVISION)
    STRING(STRIP "${RAFT_SOURCE_REVISION}" RAFT_SOURCE_REVISION)
    SET_PROPERTY(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CRAFT_VERSION_FILE}")
  ELSE()
    SET(RAFT_SOURCE_REVISION "unknown")
  ENDIF()
ENDIF()

# Fallback to "unknown" if the revision is empty (e.g., empty CRAFT_VERSION
# or GIT_COMMIT file).
IF (NOT RAFT_SOURCE_REVISION)
  SET(RAFT_SOURCE_REVISION "unknown")
ENDIF()

CONFIGURE_FILE(
  "${CMAKE_CURRENT_SOURCE_DIR}/raft_version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/raft_version.h"
  @ONLY)

# raft.cc includes the generated raft_version.h from the build directory.
INCLUDE_DIRECTORIES(${CMAKE_CURRENT_BINARY_DIR})

# Ship the version file with the server so tooling can pick the matching
# external mariadb-raft build without starting the server.
INSTALL(FILES "${MARIADB_RAFT_VERSION_FILE}"
  DESTINATION ${INSTALL_MYSQLSHAREDIR}
  COMPONENT Server)

#RAFT plugin library
SET(RAFT_SOURCES
  raft_helpers.cc
  raft_write_set.cc
  raft_server_manager.cc
  raft_service.cc
  raft_state.cc
  raft_endpoints.cc
  raft_encryption.cc
  )
ADD_LIBRARY(raft_lib STATIC ${RAFT_SOURCES})
TARGET_LINK_LIBRARIES(raft_lib mraft_common craft_common)

# craft_ssl_ctx names no TLS library of its own. It is defined before the
# ADD_DEFINITIONS(${SSL_DEFINES}) above takes effect, so it gets the defines
# per target. Without them wolfSSL's OpenSSL compatibility layer, which
# craft_ssl_ctx is built on, compiles out.
IF (POLICY CMP0079)
  CMAKE_POLICY(SET CMP0079 NEW)
ENDIF()
TARGET_INCLUDE_DIRECTORIES(craft_ssl_ctx SYSTEM PUBLIC ${SSL_INCLUDE_DIRS})
TARGET_LINK_LIBRARIES(craft_ssl_ctx PUBLIC ${SSL_LIBRARIES})
IF (SSL_DEFINES)
  TARGET_COMPILE_DEFINITIONS(craft_ssl_ctx PUBLIC ${SSL_DEFINES})
ENDIF()

ADD_LIBRARY(raft_tls_lib STATIC raft_tls_stream.cc)
TARGET_LINK_LIBRARIES(raft_tls_lib craft_common craft_ssl_ctx)

#RAFT plugin
MYSQL_ADD_PLUGIN(raft raft.cc
    MODULE_ONLY RECOMPILE_FOR_EMBEDDED
    COMPONENT Server
    LINK_LIBRARIES raft_lib raft_tls_lib
)

IF (NOT BUILD_TESTING)
  RETURN()
ENDIF()

# Unit tests
ADD_EXECUTABLE(raft_test
raft_test.cc
raft_state_test.cc)

TARGET_LINK_LIBRARIES(raft_test raft_lib craft_unittest
 craft_common dbug)
ADD_TEST(NAME raft_test
  COMMAND raft_test)
