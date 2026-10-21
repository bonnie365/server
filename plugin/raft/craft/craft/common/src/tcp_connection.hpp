/*
 * Copyright (C) 2025,2026 MariaDB plc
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

#pragma once
#ifndef CRAFT_ASIO_TCP_CONNECTION_HPP
#define CRAFT_ASIO_TCP_CONNECTION_HPP

#include "craft/clock.hpp"
#include "craft/cluster_io_stream.hpp"
#include "craft/id.hpp"
#include "craft/io_service.hpp"
#include "craft/io_service_handler.hpp"
#include "craft/message_frame.hpp"
#include "craft/ptree.hpp"

#include "stream_connection.hpp"
#include "async_stream_socket.hpp"


// #include <boost/system/error_code.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include "disable_warnings.hpp"

namespace craft {
class Parser;
class UriParser;
class RpcParser;
class ClusterIoServiceImpl;


class TcpConnection : public std::enable_shared_from_this<TcpConnection>,
                      public StreamConnection,
                      public AsyncStreamSocket {
public:
  enum state { connecting, handshake_sent, handshake_wait, established };
  using PendingMap = std::map<Address, std::shared_ptr<TcpConnection>>;
  using EstablishedMap = std::multimap<Id, std::shared_ptr<TcpConnection>>;
  using HandlerSet = std::set<std::pair<Id, craft::Rpc::type_id>>;

  TcpConnection(ClusterIoServiceImpl& io_service,
                PendingMap* pending,
                EstablishedMap* connections);
  ~TcpConnection() override;

  // begin StreamConnection
  void async_connect(
    const Address& address, std::optional<Address> bind_address) override;
  void close() override;
  void become_established() override;
  std::shared_ptr<IoService::connection_handle>
  convert_to_connection_handle() override;
  void keepalive(bool force = false) override;
  int send_handshake_response(const std::string&, bool success) override;
  void async_send(const Id&, const std::shared_ptr<const Buffer>&,
    MessageFrame::Type message_type) override;
  // end StreamConnection

  // begin AsyncStreamSocket
  std::shared_ptr<AsyncStreamSocket> get_shared() override
  {
    return shared_from_this();
  }
  // end AsyncStreamSocket

  void assign_addresses();
  void notify_accepted();
  void notify_connected();
  void notify_disconnected() const;
  void notify_send_buffer_size() const;

  void start_keepalive_timer();
  void keepalive_timer_handler();

  void connect_handler(const ErrorCode& ec);
  void handle_handshake();
  void handle_handshake_response();
  void write_handler(
    const ErrorCode& ec, size_t bytes_transferred);

  void read_handler(
    const ErrorCode& ec, size_t bytes_transferred);
  size_t read_completion_condition(
    const ErrorCode& ec, size_t bytes_transferred);
  using SerializedMessageFrame
    = std::array<unsigned char, sizeof(MessageFrame)>;
  const std::pair<SerializedMessageFrame, std::shared_ptr<const Buffer>>&
  push_back(
    const MessageFrame& header, const std::shared_ptr<const Buffer>& data);
  void pop_front();

  void wait_handshake();
  void start_read();
  // Handle one RPC message buffer.
  void services(const ServiceList& services) { services_ = services; }

  const ServiceList& services() const { return services_; }

  const Address& local_address() const { return local_address_; }
  const Address& remote_address() const { return remote_address_; }

  Clock::time_point timestamp() const { return timestamp_; }

  void remove_from_connections();

  bool forwards_to(const Id& target, Rpc::type_id type) const
  {
    return handlers_.count(std::make_pair(target, type)) > 0;
  }

  Ptree as_ptree() const;

private:
  friend class ClusterIoServiceImpl;
  friend class ClusterIoService;
  TcpConnection(const TcpConnection&) = delete;
  TcpConnection& operator=(const TcpConnection&) = delete;

  int send_handshake(const std::string&);
  void handle_handshake_sent();
  void handle_keepalive(const std::shared_ptr<const Buffer>&);
  void handle_relayed_broadcast(const std::shared_ptr<const Buffer>&);
  void remove_from_pending();
  void update_services(const ServiceList&);
  void send_pending_messages();

  std::mutex mutex_;
  ClusterIoServiceImpl& io_service_;
  /* Pointer to map of pending connections where this connection belongs. */
  PendingMap* pending_;
  /* Pointer to map of established connections where this connection belongs. */
  EstablishedMap* connections_;
  enum state state_;
  boost::asio::ip::tcp::resolver resolver_;
  std::shared_ptr<const Buffer> pending_handshake_;
  std::deque<std::pair<SerializedMessageFrame, std::shared_ptr<const Buffer>>>
    messages_;
  std::size_t buffered_bytes_;
  std::size_t bytes_sent_;
  MessageFrame recv_header_;
  boost::asio::streambuf recv_buffer_;
  std::unique_ptr<UriParser> uri_parser_;
  std::unique_ptr<RpcParser> rpc_parser_;
  Parser* parser_;
  ServiceList services_;
  HandlerSet handlers_;
  std::string initial_rest_call_;
  Address local_address_;
  Address remote_address_;

  Clock::time_point timestamp_;
  Clock::duration timeout_;
  std::shared_ptr<IoService::deadline_timer> keepalive_timer_;
  bool closed_{false};
  /* Observers are notified of a disconnect only after a notified connect
   * or accept. */
  bool connected_notified_{false};
};

static inline std::ostream& operator<<(std::ostream& os, TcpConnection::state state)
{
  switch (state) {
  case TcpConnection::connecting:
    os << "connecting";
    break;
  case TcpConnection::handshake_sent:
    os << "handshake_sent";
    break;
  case TcpConnection::handshake_wait:
    os << "handshake_wait";
    break;
  case TcpConnection::established:
    os << "established";
    break;
  default:
    os << "unknown";
  }
  return os;
}

} // namespace craft

#include "enable_warnings.hpp"

#endif // CRAFT_ASIO_TCP_CONNECTION_HPP
