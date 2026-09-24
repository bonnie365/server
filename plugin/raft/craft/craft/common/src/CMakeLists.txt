#
# Copyright (C) 2022-2026 Codership Oy <info@codership.com>
#

# Craft common library
add_library(craft_common STATIC
  address.cpp
  admin_info.cpp
  async_stream_socket.cpp
  backtrace.cpp
  buffer.cpp
  capnp_handlers.cpp
  capnp_helpers.cpp
  certifier.cpp
  client.cpp
  client_info.cpp
  client_persistent_state.cpp
  client_rpc.cpp
  clock.cpp
  clock_source.cpp
  cluster_io_service.cpp
  cluster_io_service_impl.cpp
  cluster_io_stream.cpp
  const_buffer.cpp
  crc.cpp
  deadline_timer_state.cpp
  event.cpp
  exception.cpp
  file_handle.cpp
  handler_maps.cpp
  id.cpp
  io_service.cpp
  io_service_handler.cpp
  io_tracker.cpp
  leader_info.cpp
  leader_tracker.cpp
  leader_tracker_rpc.cpp
  log_observer.cpp
  logger.cpp
  message_frame.cpp
  persistent_file_store.cpp
  ptree.cpp
  rest.cpp
  rest_handshake.cpp
  rolling_mean.cpp
  rpc.cpp
  rpc_id.cpp
  rpc_dispatch.cpp
  rpc_pipeline.cpp
  server_info.cpp
  segment_router.cpp
  ssl_config.cpp
  state_id.cpp
  tcp_connection.cpp
  tcp_stream.cpp
  wire_protocol.cpp
  )

# See cmake/boost.cmake for rationale.
craft_boost_asio_suppress_null_dereference(
  address.cpp
  async_stream_socket.cpp
  cluster_io_service.cpp
  cluster_io_service_impl.cpp
  ptree.cpp
  tcp_connection.cpp)

# Ensure operator names are enabled for crc.cpp to work with boost/crc.hpp
set_source_files_properties(crc.cpp PROPERTIES COMPILE_FLAGS -foperator-names)

target_compile_definitions(craft_common PRIVATE
  -DBOOST_USER_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/stacktrace_format.hpp")

if (CRAFT_HAVE_BACKTRACE)
  target_compile_definitions(craft_common PRIVATE -DBOOST_STACKTRACE_USE_BACKTRACE)
endif()

target_link_libraries(craft_common
  PUBLIC
  craft_common_headers
  craft_capnp
  ${CRAFT_BACKTRACE_LIBRARIES}
  pthread
  dl)

# TLS context checks. The consumer links the TLS library to this target.
add_library(craft_ssl_ctx STATIC ssl_context.cpp)
target_link_libraries(craft_ssl_ctx PUBLIC craft_common_headers)

# Library to get internal header in. Don't expect this to be stable.
add_library(craft_internal_headers INTERFACE)
target_include_directories(craft_internal_headers
  INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}
  )
