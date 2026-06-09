#
# Copyright (C) 2023-2024 Codership Oy <info@codership.com>
# Copyright (C) 2025 MariaDB Corp
#

set(CAPNP_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")

capnp_generate_cpp(CRAFT_CAPNP_SOURCES CRAFT_CAPNP_HEADERS
  protocol.capnp
  )
add_custom_target(craft_capnp_headers
  ALL
  DEPENDS ${CRAFT_CAPNP_HEADERS})
add_library(craft_capnp STATIC ${CRAFT_CAPNP_SOURCES})
# Generated capnp code trips -Wpedantic ("extra ';'" after CAPNP_DEFINE_ENUM).
target_compile_options(craft_capnp PRIVATE -Wno-pedantic)
target_link_libraries(craft_capnp CapnProto::capnp CapnProto::capnp-json)
add_dependencies(craft_capnp craft_capnp_headers)
target_include_directories(craft_capnp SYSTEM INTERFACE
  ${CMAKE_CURRENT_BINARY_DIR})
