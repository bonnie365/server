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

#include "mraft/sst_protocol.hpp"

#include "craft/endpoints.hpp"
#include "craft/logger.hpp"
#include "craft/ptree.hpp"
#include "craft/rest.hpp"
#include "craft/rest_handshake.hpp"
#include "craft/cluster_name.hpp"

#include <boost/exception/diagnostic_information.hpp>

// TODO: This is copy paste from code which did something else,
// reverse the mapping to map by stage.
static const std::map<std::string, mraft::SstStage> stage_map {
  { "requesting", mraft::SstStage::requesting },
  { "becoming_donor", mraft::SstStage::becoming_donor },
  { "donating", mraft::SstStage::donating },
  { "complete", mraft::SstStage::complete },
  { "declined", mraft::SstStage::declined },
  { "failed", mraft::SstStage::failed }
};

static mraft::SstStage get_stage(const std::string& str)
{
  auto it = stage_map.find(str);
  if (it == stage_map.end()) {
    std::ostringstream os;
    os << "Unknown stage: " << str;
    throw craft::RuntimeError(os.str());
  }
  return it->second;
}

std::ostream& mraft::operator<<(std::ostream& os, mraft::SstStage stage)
{
  auto it = std::find_if(stage_map.begin(), stage_map.end(),
    [stage](const auto& p) { return p.second == stage; });
  if (it != stage_map.end()) {
    return (os << it->first);
  }
  return (os << "unknown");
}

/***********************************************************************
                            Request handle
*************************************************************************/

mraft::SstRequestHandle::SstRequestHandle(
  const std::shared_ptr<craft::IoService::connection_handle>& connection,
  const std::string& method, const std::string& receive_address,
  craft::Capabilities negotiated_caps)
  : m_connection { connection }
  , m_method { method }
  , m_receive_address { receive_address }
  , m_negotiated_caps { negotiated_caps }
{
}

void mraft::SstRequestHandle::decline(const std::string& reason)
{
  craft::log_info() << "Sending decline to joiner, reason: " << reason;
  auto response_str = std::make_shared<std::string>(
    craft::RestHandshake::build_success_response({
      {"stage", "declined"},
      {"reason", reason},
      {"version", "1"},
      {"caps", craft::RestHandshake::caps_to_string(m_negotiated_caps)}
    }));
  m_connection->async_write(
    craft::ConstBuffer { response_str->data(), response_str->size() },
    [response_str /* capture to keep alive */](auto, auto) {});
}

void mraft::SstRequestHandle::complete(const std::string& message)
{
  craft::log_info() << "Sending complete to joiner, message: " << message;

  std::shared_ptr<std::string> response_str = std::make_shared<std::string>(
    craft::RestHandshake::build_success_response({
      {"stage", "complete"},
      {"reason", message},
      {"version", "1"},
      {"caps", craft::RestHandshake::caps_to_string(m_negotiated_caps)}
    }));
  m_connection->async_write(
    craft::ConstBuffer { response_str->data(), response_str->size() },
    [self = shared_from_this(), response_str /* capture to keep alive */](
      auto, auto) { self->wait_client_close(); });
}

void mraft::SstRequestHandle::fail(const std::string& reason)
{
  craft::log_info() << "Sending failed to joiner, reason: " << reason;
  std::shared_ptr<std::string> response_str = std::make_shared<std::string>(
    craft::RestHandshake::build_success_response({
      {"stage", "failed"},
      {"reason", reason},
      {"version", "1"},
      {"caps", craft::RestHandshake::caps_to_string(m_negotiated_caps)}
    }));
  m_connection->async_write(
    craft::ConstBuffer { response_str->data(), response_str->size() },
    [response_str /* capture to keep alive */](auto, auto) {});
}

void mraft::SstRequestHandle::wait_client_close()
{
  // Wait until client closes. Todo timeout.
  m_connection->async_read_until(
    m_read_buf, '\n', [self = shared_from_this()](auto /*ec*/, auto) {});
}

/***********************************************************************
                               Server
*************************************************************************/

mraft::SstServer::SstServer(
  craft::IoService& io_service, SstRequestHandlerType handler)
  : m_io_service { io_service }
  , m_handler { handler }
{
  m_io_service.register_rest(
    craft::endpoint::sst, [this](auto handle, const auto& query) {
      handle_request(std::move(handle), query);
    });
}

mraft::SstServer::~SstServer()
{
  m_io_service.deregister_rest(craft::endpoint::sst);
}

void mraft::SstServer::handle_request(
  const std::shared_ptr<craft::IoService::connection_handle>& connection,
  const std::string& query)
try {
  craft::log_info() << "Got SST request: " << query;
  auto query_kv = craft::rest::parse_query(query);

  // Version negotiation (v1 supports version 1)
  constexpr int sst_min_version = 1;
  constexpr int sst_max_version = 1;
  auto version_result = craft::RestHandshake::negotiate_version(
    query_kv, sst_min_version, sst_max_version);

  if (!version_result.success) {
    craft::log_warning() << "SST version negotiation failed: "
                         << version_result.error_message;
    auto error_response = std::make_shared<std::string>(
      craft::RestHandshake::build_error_response(version_result.error_message));
    connection->async_write(
      craft::ConstBuffer { error_response->data(), error_response->size() },
      [error_response](auto, auto) {});
    return;
  }

  const auto method = craft::RestHandshake::get_param_base64(query_kv, "method");
  const auto receive_address =
    craft::RestHandshake::get_param_base64(query_kv, "receive_address");
  const auto local_cluster_name = m_io_service.get_cluster_name();

  if (!craft::RestHandshake::validate_cluster_name(query_kv,
                                                      local_cluster_name))
  {
    craft::log_warning() << "Cluster name mismatch";
    auto handle = std::make_shared<SstRequestHandle>(
      connection, method, receive_address, craft::CAP_NONE);
    handle->decline("Cluster name mismatch");
    return;
  }

  // Capability negotiation
  auto caps_result = craft::RestHandshake::negotiate_capabilities(
    query_kv, craft::CAP_NONE);

  auto handle = std::make_shared<SstRequestHandle>(
    connection, method, receive_address, caps_result.negotiated_caps);
  m_handler(handle); // Transfers control to handler
} catch (const std::exception& e) {
  craft::log_error() << "Failed to handle SST request: " << e.what();
}

/***********************************************************************
                               Client
*************************************************************************/

mraft::SstClient::SstClient(
  craft::IoService& ios, notification_handler_type handler)
  : m_ios { ios }
  , m_handler { handler }
{
}

void mraft::SstClient::request(const craft::Address& address,
  const std::string& method, const std::string& receive_address)
{
  LOG_DEBUG_F("sst_client") << "Request: " << address << " method: " << method
                            << " receive_address: " << receive_address;
  m_method = method;
  m_receive_address = receive_address;
  m_ios.async_connect(
    address, [self = shared_from_this()](const auto& ec, auto connection) {
      self->m_connection = connection;
      self->handle_connect(ec);
    });
}

void mraft::SstClient::close()
{
  if (m_connection) {
    m_connection->cancel();
  }
  m_connection = nullptr;
}

void mraft::SstClient::notify_failed(
  const craft::error_code& ec, SstStage stage, const std::string& msg)
{
  LOG_DEBUG_F("sst_client")
    << "Notify failed: stage: " << stage << ": " << ec.message();
  m_handler(ec, stage, msg);
}

void mraft::SstClient::handle_connect(const craft::error_code& ec)
{
  LOG_DEBUG_F("sst_client") << "Handle connect: " << ec;
  if (ec) {
    notify_failed(ec, SstStage::requesting, "Connect failed");
    return;
  }
  send_request();
}

void mraft::SstClient::send_request()
{
  auto request = std::make_shared<std::string>(craft::endpoint::sst);
  *request += "?";
  *request += "method=";
  *request += craft::RestHandshake::base64_encode(m_method);
  *request += "&receive_address=";
  *request += craft::RestHandshake::base64_encode(m_receive_address);
  *request += "&v=1";
  auto cluster_name = m_ios.get_cluster_name();
  if (cluster_name.has_value()) {
    *request += "&cluster_name=" + *cluster_name;
  }
  *request += "\n";

  craft::log_info() << "Sending request: " << *request;
  m_connection->async_write(
    craft::ConstBuffer(request->data(), request->size()),
    [self = shared_from_this(), request](auto ec, auto) {
      if (ec) {
        self->notify_failed(ec, SstStage::requesting, "Sending request failed");
        return;
      }
      self->receive_result();
    });
}

void mraft::SstClient::receive_result()
{
  m_connection->async_read_until(m_read_buf, '\n',
    [self = shared_from_this()](auto ec, auto bytes_transferred) {
      if (ec) {
        std::ostringstream os;
        os << "Reading response failed: " << bytes_transferred;
        self->notify_failed(ec, SstStage::requesting, os.str());
        return;
      }
      self->handle_result();
    });
}

void mraft::SstClient::handle_result()
try {
  std::istream is(&m_read_buf);
  std::string line;
  std::getline(is, line, '\n');
  std::istringstream iss(line);
  craft::Ptree result;
  craft::read_json(iss, result);
  const auto stage_str = result.get("stage", "unknown");
  const auto reason_str = result.get("reason", "unknown");

  auto stage = get_stage(stage_str);
  m_handler(craft::error_code(), stage, reason_str);
} catch (const boost::exception& e) {
  using namespace boost::system;
  notify_failed(errc::make_error_code(errc::protocol_error),
    SstStage::requesting, boost::diagnostic_information(e));
}
