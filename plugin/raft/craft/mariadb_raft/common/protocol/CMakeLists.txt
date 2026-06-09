#
# Copyright (C) 2025 MariaDB Corp
#
# MariaDB Raft protocol library using Cap'n Proto serialization
#

set(CAPNP_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")

capnp_generate_cpp(MRAFT_CAPNP_SOURCES MRAFT_CAPNP_HEADERS
  mraft_protocol.capnp
  )

add_custom_target(mraft_protocol_headers
  ALL
  DEPENDS ${MRAFT_CAPNP_HEADERS})

add_library(mraft_protocol STATIC ${MRAFT_CAPNP_SOURCES})
# Generated capnp code trips -Wpedantic ("extra ';'" after CAPNP_DEFINE_ENUM).
target_compile_options(mraft_protocol PRIVATE -Wno-pedantic)
target_link_libraries(mraft_protocol CapnProto::capnp CapnProto::capnp-json)
add_dependencies(mraft_protocol mraft_protocol_headers)
target_include_directories(mraft_protocol SYSTEM INTERFACE
  ${CMAKE_CURRENT_BINARY_DIR})
