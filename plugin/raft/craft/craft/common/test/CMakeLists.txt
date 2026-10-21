#
#  Copyright (C) 2024 Codership Oy <info@codership.com>
#

if (NOT BUILD_TESTING)
  return()
endif()

include(CTest)

enable_testing()
include_directories(${PROJECT_SOURCE_DIR}/src)

add_library(craft_test_headers INTERFACE)
target_include_directories(craft_test_headers
  INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  )
add_library(craft_unittest STATIC
  mock_io_service.cpp
  unittest.cpp
)
target_link_libraries(craft_unittest
  PUBLIC
  craft_test_headers
  craft_internal_headers
  craft_common_headers
  craft_capnp # Needed by fake_event_store.cpp
  CapnProto::kj
  )

# Collect test sources
set(CRAFT_TEST_SOURCES
  address_test.cpp
  admin_info_test.cpp
  capnp_helpers_test.cpp
  client_info_test.cpp
  client_rpc_test.cpp
  client_test.cpp
  cluster_io_service_test.cpp
  const_buffer_sequence_test.cpp
  craft_test.cpp
  crc_test.cpp
  deadline_timer_test.cpp
  event_test.cpp
  id_test.cpp
  leader_tracker_rpc_test.cpp
  leader_tracker_test.cpp
  message_frame_test.cpp
  ptree_test.cpp
  rest_handshake_test.cpp
  ssl_config_test.cpp
  rest_test.cpp
  rolling_mean_test.cpp
  latency_tracker_test.cpp
  rpc_dispatch_test.cpp
  rpc_pipeline_test.cpp
  segment_router_test.cpp
  seqmap_test.cpp
  server_info_test.cpp
  state_id_test.cpp
  tcp_stream_test.cpp
  types_test.cpp
)

# Add SSL test if SSL support is enabled
if(CRAFT_WITH_SSL AND TARGET craft_openssl)
  list(APPEND CRAFT_TEST_SOURCES ssl_stream_test.cpp)
  message(STATUS "Adding SSL stream tests")
endif()

add_executable(craft_test ${CRAFT_TEST_SOURCES})

# Ensure operator names are enabled for crc_test.cpp to work with boost/crc.hpp
set_source_files_properties(crc_test.cpp PROPERTIES COMPILE_FLAGS -foperator-names)

# See cmake/boost.cmake for rationale.
craft_boost_asio_suppress_null_dereference(
  cluster_io_service_test.cpp
  tcp_stream_test.cpp)

# Link libraries to craft_test
set(CRAFT_TEST_LIBRARIES
  craft_common
  craft_unittest
)
target_link_libraries(craft_test ${CRAFT_TEST_LIBRARIES})
add_test(
  NAME craft_test
  COMMAND craft_test
  )

