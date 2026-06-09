/*
 * Copyright (C) 2025 MariaDB plc
 *
 * This file is dual licensed under GPLv2 and a Commercial License.
 * You may choose to use this file under either license.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

#include "wire_protocol.hpp"

#include "craft/endpoints.hpp"
#include "craft/logger.hpp"
#include "craft/ptree.hpp"
#include "craft/rest_handshake.hpp"

#include "craft/buffer.hpp"
#include "craft/exception.hpp"

#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>

#include <sstream>

bool craft::is_valid_cluster_name(const std::string& name)
{
  if (name.empty() || name.length() > 64) {
    return false;
  }

  for (char c : name) {
    if (!((c >= 'a' && c <= 'z') ||
          (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') ||
          c == '-' || c == '_' || c == '.')) {
      return false;
    }
  }
  return true;
}

void craft::append(const craft::handshake_response& response, std::string& str)
{
  Ptree result;
  result.put("status",
    response.status() == craft::handshake_response::success ? "success"
                                                            : "error");
  result.put("message", response.message());
  std::ostringstream oss;
  write_json(oss, result, true);
  str += oss.str();
}

size_t craft::read(const std::string& response_str, size_t offset,
  craft::handshake_response& response)
try {
  assert(offset == 0);
  std::istringstream iss(response_str);
  Ptree response_value;
  read_json(iss, response_value);
  enum handshake_response::status status;
  if (response_value.get("status", "error") == "success")
    status = handshake_response::success;
  else
    status = handshake_response::failure;
  std::string message = response_value.get("message", "");
  response = handshake_response(status, message);
  return offset + static_cast<size_t>(iss.tellg());
} catch (const boost::exception& e) {
  throw RuntimeError(
    std::string("Failed to parse handshake_response: ") + response_str);
}

#include "rpc_dispatch.hpp"
#include "stream_connection.hpp"

#include <functional>
// URI Parser

craft::UriParser::UriParser(
  const std::map<std::string, craft::IoService::rest_handler_type>& rest,
  std::optional<std::string> cluster_name)
  : rest_(rest)
  , cluster_name_(std::move(cluster_name))
{
}

int craft::UriParser::parse_and_enqueue(StreamConnection& connection,
  const std::shared_ptr<const Buffer>& buffer,
  const RpcReader&,
  const Id&,
  MessageFrame::Type)
{
  try {
    std::istringstream is(std::string(buffer->data(), buffer->size()));
    std::string str;
    std::getline(is, str);
    craft::rest::uri uri { std::string(str.data(), str.size()) };
    return dispatch(connection, uri);
  }
  catch (const std::exception& e) {
    log_error() << "Error while parsing: " << e.what();
  }
  return 0;
}

static int send_handshake_response(
  craft::StreamConnection& connection, craft::Capabilities negotiated_caps)
{
  auto response_str = craft::RestHandshake::build_success_response({
    {"status", "success"},
    {"version", "1"},
    {"caps", craft::RestHandshake::caps_to_string(negotiated_caps)}
  });
  LOG_DEBUG_F("uri_parser") << "Send handshake response " << response_str;
  return connection.send_handshake_response(response_str, true);
}

static int send_handshake_failure(
  craft::StreamConnection& connection, const std::string& message = "invalid_endpoint")
{
  auto response_str = craft::RestHandshake::build_error_response(message);
  LOG_DEBUG_F("uri_parser") << "Send handshake response " << response_str;
  return connection.send_handshake_response(response_str, false);
}

bool craft::validate_cluster_name_match(
  const std::string& received,
  const std::optional<std::string>& local)
{
  /*
    If server has a cluster name configured, require the client to provide
    the same non-empty name. An empty client cluster_name is treated as a
    mismatch when the server has a name configured.
  */
  if (local.has_value()) {
    if (received.empty()) {
      return false;
    }
    return received == *local;
  }
  else if (received.empty()) {
      return true;
  }

  return false;
}

int craft::UriParser::dispatch(
  StreamConnection& connection, const craft::rest::uri& uri)
{
  LOG_DEBUG_F("uri_parser") << "Received request " << uri.path();
  if (uri.path() == endpoint::rpc) {
    auto query_params = craft::rest::parse_query(uri.query());

    // Version negotiation (v1 supports version 1)
    constexpr int rpc_min_version = 1;
    constexpr int rpc_max_version = 1;
    auto version_result = craft::RestHandshake::negotiate_version(
      query_params, rpc_min_version, rpc_max_version);

    if (!version_result.success) {
      log_warning() << "RPC version negotiation failed: "
                   << version_result.error_message;
      send_handshake_failure(connection, version_result.error_message);
      return 1;
    }

    auto received_cluster_name =
      craft::RestHandshake::get_param(query_params, "cluster_name");

    if (!received_cluster_name.empty() &&
        !craft::is_valid_cluster_name(received_cluster_name)) {
      log_warning() << "Invalid cluster name format: " << received_cluster_name;
      send_handshake_failure(connection, "Invalid cluster name format");
      return 1;
    }

    if (!validate_cluster_name_match(received_cluster_name, cluster_name_)) {
      log_warning() << "Cluster name mismatch: received '" << received_cluster_name
                    << "' local '" << (cluster_name_.has_value() ? *cluster_name_ : "<none>") << "'";
      send_handshake_failure(connection, "Cluster name mismatch");
      return 1;
    }

    // Capability negotiation (v1 supports no additional capabilities yet)
    constexpr craft::Capabilities server_caps = craft::CAP_NONE;
    auto caps_result = craft::RestHandshake::negotiate_capabilities(
      query_params, server_caps);

    if (send_handshake_response(connection, caps_result.negotiated_caps)) {
      return 1;
    }
    return 0;
  } else if (rest_.find(uri.path()) != rest_.end()) {
    LOG_DEBUG_F("uri_parser") << "rest query: " << uri.path();
    auto connection_handle = connection.convert_to_connection_handle();
    rest_.find(uri.path())->second(std::move(connection_handle), uri.query());
  } else {
    log_warning() << "Unhandled rest endpoint: " << uri.path();
    send_handshake_failure(connection);
  }

  return 1;
}

int craft::UriParser::dispatch(StreamConnection&)
{
  // URI requests are dispatched straight after parsing.
  return 0;
}

// RPC Parser

craft::RpcParser::RpcParser(RpcDispatch& rpc_dispatch)
  : rpc_dispatch_(rpc_dispatch)
{
}

int craft::RpcParser::parse_and_enqueue(
  StreamConnection& /*connection*/,
  const std::shared_ptr<const Buffer>& buffer,
  const RpcReader& reader,
  const Id& target,
  MessageFrame::Type message_type)
{
  auto rpc = reader.read(*buffer, message_type);
  if (rpc) {
    rpc_dispatch_.deliver(target, rpc);
  }
  return 0;
}

int craft::RpcParser::dispatch(StreamConnection&)
{
  return 0;
}
