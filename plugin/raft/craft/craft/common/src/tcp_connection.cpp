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

/*
 * Connection handshake protocol:
 *
 * First steps are executed using text protocol.
 * 1. Client sends a handshake message, containing the service point it wants to
 *    connect to.
 * 2. Server responds with a handshake response message, containing status.
 *
 * If the handshake is successful and the client requested binary protocol
 * ('/0/rpc'), the connection is upgraded to binary protocol.
 * Both sides send immediately a keepalive message to exchange list of services
 * supported by each side.
 */

#include "tcp_connection.hpp"

#include "cluster_io_service_impl.hpp"
#include "craft/capnp_helpers.hpp"
#include "craft/cluster_io_service.hpp"
#include "craft/endpoints.hpp"

#include "craft/io_service.hpp"
#include "wire_protocol.hpp"

#include "crc.hpp"
#include "runtime_assert.hpp"

#include <boost/array.hpp>
#include <boost/asio/placeholders.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>

craft::TcpConnection::TcpConnection(ClusterIoServiceImpl& io_service,
  PendingMap* pending, EstablishedMap* connections)
  : StreamConnection {}
  , AsyncStreamSocket { io_service.io_service_ }
  , mutex_()
  , io_service_(io_service)
  , pending_ { pending }
  , connections_ { connections }
  , state_(connecting)
  , resolver_(io_service.io_service())
  , messages_()
  , buffered_bytes_()
  , bytes_sent_()
  , recv_header_()
  , recv_buffer_()
  , uri_parser_(std::make_unique<UriParser>(io_service_.rest_,
      io_service.get_cluster_name()))
  , rpc_parser_(std::make_unique<RpcParser>(io_service_.rpc_dispatch_))
  , parser_(uri_parser_.get())
  , services_()
  , handlers_()
  , local_address_()
  , remote_address_()
  , timestamp_()
  , timeout_(io_service.connection_timeout_)
  , keepalive_timer_(io_service.make_deadline_timer("tcp-keepalive"))
{
  LOG_DEBUG_F("tcp_connection") << "tcp_connection constructor";
}

static const char* state_str(craft::TcpConnection::state const s)
{
  switch (s) {
  case craft::TcpConnection::state::connecting:
    return "connecting";
  case craft::TcpConnection::state::handshake_sent:
    return "handshake_sent";
  case craft::TcpConnection::state::handshake_wait:
    return "handshake_wait";
  case craft::TcpConnection::state::established:
    return "established";
  }
  assert(0);
  return "unknown";
}

craft::TcpConnection::~TcpConnection()
{
  /* close() runs disconnect notifications and tears down the transport.
   * Letting anything escape here terminates the process, and the last
   * reference to a connection is commonly dropped from an IO handler.
   * Note that the try block must be inside the destructor body: a
   * function-try-block would rethrow the caught exception on reaching the
   * end of the handler, terminating the process. */
  try {
    LOG_DEBUG_F("tcp_connection") << "tcp_connection destructor " << log_id();
    close();
  } catch (const std::exception& e) {
    log_warn() << "Failed to close connection on destruction: " << e.what();
  } catch (...) {
    log_warn() << "Failed to close connection on destruction: unknown exception";
  }
}

void craft::TcpConnection::async_connect(
  const Address& address, std::optional<Address> bind_address)
{
  LOG_DEBUG_F("tcp_connection") << log_id() << " async_connect, Connecting to " << address;
  io_service_.handlers_.for_each_connection_handler(
    [&address](const std::shared_ptr<IoServiceConnectionHandler>& handler) {
      std::ostringstream os;
      os << "Connecting: " << address;
      handler->on_event(os.str());
    });

  assert(! address.empty());

  // Find a matching acceptor for the target address if not specified
  if (!bind_address.has_value()) {
    for (const auto& acceptor_info : io_service_.acceptors_) {
      if (acceptor_info->acceptor.is_open()) {
        /* If the resolved endpoint and acceptor endpoint have the same protocol
         * family, and the acceptor is not anyaddr, bind the connected socket to
         * the acceptor endpoint address to ensure that the connections are
         * routed through the same interface where the acceptor is bound to. */

        // Skip Unix socket acceptors for network connections
        if (address.type() == Address::Type::network
          && acceptor_info->listen_address.type()
            == Address::Type::unix_socket) {
          continue;
        }

        // Skip network acceptors for Unix socket connections
        if (address.type() == Address::Type::unix_socket
          && acceptor_info->listen_address.type() == Address::Type::network) {
          continue;
        }

        // For network addresses, check protocol family matching
        if (address.type() == Address::Type::network) {
          if (acceptor_info->acceptor.is_tcp()) {
            const auto& acceptor_endpoint
              = acceptor_info->acceptor.as_tcp().local_endpoint();
            const auto& target_ip = address.ip();

            bool matching_protocol_family
              = (target_ip.is_v4()
                  && acceptor_endpoint.protocol() == boost::asio::ip::tcp::v4())
              || (target_ip.is_v6()
                && acceptor_endpoint.protocol() == boost::asio::ip::tcp::v6());

            if (matching_protocol_family
              && !acceptor_endpoint.address().is_unspecified()) {
              bind_address = Address { acceptor_endpoint.address(), 0 };
              break; // Use the first matching acceptor
            }
          }
        }
        // For Unix sockets, no binding is needed
        break;
      }
    }
  }

  // Use TCP factory for Unix domain sockets, TLS factory for network sockets.
  // A network bind address is meaningless for a Unix socket connection.
  const bool is_unix_socket = address.type() == Address::Type::unix_socket;
  const std::optional<Address> connect_bind_address =
    is_unix_socket ? std::optional<Address>{} : bind_address;
  std::unique_ptr<ClusterIoStream> stream;
  if (is_unix_socket) {
    stream = io_service_.tcp_factory_.connect(address, connect_bind_address);
  } else {
    stream = io_service_.stream_factory_.connect(address, connect_bind_address);
  }

  if (!stream) {
    remove_from_pending();
    return;
  }
  assign(std::move(stream));
  wait_connected(
    [self = shared_from_this()](const auto& ec) {
      if (ec) {
        self->remove_from_pending();
        return;
      }
      try {
        self->assign_addresses();
        self->notify_connected();
      } catch (const std::exception& e) {
        self->remove_from_pending();
      }
    },
    [self = shared_from_this()](const auto& ec) {
      self->connect_handler(ec);
    });
}

void craft::TcpConnection::close()
{
  std::lock_guard<std::mutex> lock(mutex_);
  LOG_DEBUG_F("tcp_connection")
    << "Closing connection " << log_id() << " closed: " << closed_;
  if (closed_) {
    return;
  }
  closed_ = true;
  notify_disconnected();
  remove_from_pending();
  remove_from_connections();

  craft::SegmentRouter& router= io_service_.get_segment_router();
  for (const auto& s : services_) {
    router.remove_peer(s.id(), s.type());
  }

  if (is_open()) {
    LOG_DEBUG_F("tcp_connection") << log_id() << " socket is open";
    cancel();
    if (auto stream = release()) {
      stream->shutdown();
    }
    else
    {
      LOG_DEBUG_F("tcp_connection") << log_id() << " no stream to shutdown";
    }
  }
  else {
    LOG_DEBUG_F("tcp_connection") << log_id() << " socket is not open";
  }
  try {
    LOG_DEBUG_F("tcp_connection") << log_id() << " cancel_timer";
    keepalive_timer_->cancel();
  } catch (const boost::system::system_error& e) {
    LOG_DEBUG_F("tcp_connection")
      << "Close connection deadline timer cancel exception " << log_id() << ": "
      << e.what();
  }
  LOG_DEBUG_F("tcp_connection") << log_id() << " assert succeeded";
}

void craft::TcpConnection::assign_addresses()
{
  /* Cache addresses for error diagnostics.
   * It may not be possible to obtain them after error has occurred. */
  const auto local = AsyncStreamSocket::local_address();
  if (!local) {
    CRAFT_THROW_ERROR(RuntimeError, "Could not get local endpoint address");
  }
  local_address_ = local.value();
  const auto remote = AsyncStreamSocket::remote_address();
  if (!remote) {
    CRAFT_THROW_ERROR(RuntimeError, "Could not get remote endpoint address");
  }
  remote_address_ = remote.value();
  LOG_DEBUG_F("tcp_connection")
    << "Assigned addresses " << local_address_ << " <-> " << remote_address_;
}

void craft::TcpConnection::start_keepalive_timer()
{
  if (timeout_ == Clock::Seconds { 0 }) {
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " not starting keepalive timer, timeout is 0";
    return;
  }
  LOG_DEBUG_F("tcp_connection") << log_id() << " start_keepalive_timer";
  timestamp_ = ClockSource::now();
  keepalive_timer_->expires_from_now(timeout_ / 3);
  keepalive_timer_->async_wait(
    [self = shared_from_this()]() { self->keepalive_timer_handler(); });
}

void craft::TcpConnection::keepalive_timer_handler()
{
  auto now = ClockSource::now();
  auto diff(
    std::chrono::duration_cast<std::chrono::milliseconds>(now - timestamp_)
      .count());
  LOG_DEBUG_F("tcp_connection")
    << log_id() << " keepalive_timer_handler "
    << " state: " << state_ << " now: " << now << " timestamp: " << timestamp_
    << " diff (msec): " << diff;

  if (timestamp_ + timeout_ < now) {
    craft::log_info() << "Connection timed out, no activity seen in " << diff
                      << " milliseconds" << " queue " << messages_.size() << " "
                      << log_id();
    close();
  } else {
    LOG_DEBUG_F("tcp_connection") << log_id() << " keepalive_timer_handler";
    if (state_ == established) {
      keepalive();
    }
    keepalive_timer_->expires_from_now(timeout_/3);
    keepalive_timer_->async_wait([self = shared_from_this()]() {
      self->keepalive_timer_handler();
    });
  }
}

void craft::TcpConnection::remove_from_pending()
{
  if (pending_ == nullptr) {
    return;
  }
  auto it = std::find_if(pending_->begin(), pending_->end(),
    [this](const auto& val) { return val.second.get() == this; });
  if (it != pending_->end()) {
    pending_->erase(it);
  }
  pending_ = nullptr;
}

void craft::TcpConnection::remove_from_connections()
{
  if (connections_ == nullptr) {
    return;
  }
  auto find_self = [this]() {
    return std::find_if(connections_->begin(), connections_->end(),
      [this](const auto& val) { return val.second.get() == this; });
  };
  for (auto it = find_self(); it != connections_->end(); it = find_self()) {
    connections_->erase(it);
  }
  io_service_.notify_removed(this);
  connections_ = nullptr;
}

void craft::TcpConnection::notify_accepted()
{
  connected_notified_ = true;
  io_service_.handlers_.for_each_connection_handler(
    [id = log_id(), remote_address = remote_address()](
      const std::shared_ptr<IoServiceConnectionHandler>& handler) {
      std::ostringstream os;
      os << "Connection " << id << " accepted: " << remote_address;
      handler->on_event(os.str());
    });

  io_service_.notify_observers([this](auto obs) {
    obs->notify_connected(
                         {this->stream_ptr(), local_address_.to_string(),
                         remote_address_.to_string(), this->scheme()});
  });
  io_service_.io_tracker_.record_connection(*this, "accepted");
}

void craft::TcpConnection::notify_connected()
{
  connected_notified_ = true;
  io_service_.handlers_.for_each_connection_handler(
    [id = log_id(), remote_address = remote_address()](
      const std::shared_ptr<IoServiceConnectionHandler>& handler) {
      std::ostringstream os;
      os << "Connection " << id << " connected: " << remote_address;
      handler->on_event(os.str());
    });
  io_service_.notify_observers([this](auto obs) {
    obs->notify_connected(
                         {this->stream_ptr(), local_address_.to_string(),
                         remote_address_.to_string(), this->scheme()});
  });
  io_service_.io_tracker_.record_connection(*this, "connected");
}

void craft::TcpConnection::notify_disconnected() const
{
  /* stream_ptr() is null after conversion to a connection handle. */
  if (connected_notified_ && stream_ptr()) {
    io_service_.notify_observers(
      [this](auto obs) { obs->notify_disconnected(this->stream_ptr()); });
  }
  io_service_.io_tracker_.record_connection(*this, "disconnected");
}

void craft::TcpConnection::notify_send_buffer_size() const
{
  io_service_.notify_observers([this](auto obs) {
    obs->notify_send_buffer_size(this, buffered_bytes_ - bytes_sent_);
  });
}

void craft::TcpConnection::connect_handler(const ErrorCode& ec)
{
  LOG_DEBUG_F("tcp_connection") << log_id() << " connect_handler: " << ec;
  if (!ec) {
    try {
      send_handshake(endpoint::rpc);
      start_keepalive_timer();
    } catch (const boost::system::system_error& e) {
      LOG_DEBUG_F("tcp_connection")
        << log_id() << " caught system error in connection hander: " << e.what();
      remove_from_pending();
    } catch (const std::exception& e) {
      LOG_DEBUG_F("tcp_connection")
        << log_id() << " caught exception in connection hander: " << e.what();
      remove_from_pending();
    }
  } else {
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " connection error in connection hander: " << ec;
    remove_from_pending();
  }
}

void craft::TcpConnection::handle_handshake()
{
  assert(state_ != established);
  io_service_.io_tracker_.record_connection(*this, "handshake_received");

  std::istream is(&recv_buffer_);
  std::string handshake_str;
  std::getline(is, handshake_str);
  LOG_DEBUG_F("tcp_connection") << log_id() << " handshake: " << handshake_str;
  initial_rest_call_ = handshake_str;
  auto buffer { std::make_shared<Buffer>(
    handshake_str.data(), handshake_str.data() + handshake_str.size()) };
  if (parser_->parse_and_enqueue(*this, buffer, io_service_.rpc_reader_, Id())) {
    LOG_DEBUG_F("tcp_connection") << "Remove connection " << log_id();
    remove_from_connections();
  }
}

void craft::TcpConnection::handle_handshake_response()
{
  io_service_.io_tracker_.record_connection(
    *this, "handshake_response_received");

  std::istream is(&recv_buffer_);
  std::string str;
  std::getline(is, str);
  LOG_DEBUG_F("tcp_connection") << log_id() << " handshake response: " << str;
  craft::handshake_response hsr;
  craft::read(str, 0, hsr);
  if (hsr.status() == craft::handshake_response::success) {
    become_established();
    keepalive(); /* Send keepalive to exchange service information */
    /* Receive buffer may contain also keepalive, after read. If yes,
     * handle it here too. */
    if (read_completion_condition(error_code {}, recv_buffer_.size()) == 0) {
      read_handler(error_code {}, recv_buffer_.size());
    } else {
      start_read();
    }
  } else {
    remove_from_connections();
  }
}

void craft::TcpConnection::send_pending_messages()
{
  ConstBufferSequence cbs;
  for (const auto& msg : messages_) {
    cbs.append(
      { reinterpret_cast<const Byte*>(msg.first.data()), msg.first.size() });
    cbs.append({ msg.second->data(), msg.second->size() });
  }
  async_write(cbs,
    [self = shared_from_this()](
      const error_code& ec, size_t bytes_transferred) {
      self->write_handler(ec, bytes_transferred);
    });
}

void craft::TcpConnection::write_handler(
  const ErrorCode& ec, size_t bytes_transferred)
{
  if (ec) {
    LOG_DEBUG_F("tcp_connection") << log_id() << " write handler connection error: " << ec;
    remove_from_connections();
    close();
    return;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  io_service_.stats.bytes_sent += bytes_transferred;

  assert(messages_.empty() == false);
  bytes_sent_ += bytes_transferred;

  while (messages_.empty() == false
    && bytes_sent_
      >= (sizeof(craft::MessageFrame) + messages_.front().second->size())) {
    bytes_sent_
      -= (sizeof(craft::MessageFrame) + messages_.front().second->size());
    pop_front();
  }

  assert((messages_.empty() == true && bytes_sent_ == 0)
    || (messages_.empty() == false
      && bytes_sent_
        < sizeof(craft::MessageFrame) + messages_.front().second->size()));
  if (bytes_sent_ == 0 && messages_.empty() == false) {
    send_pending_messages();
  }
}

void craft::TcpConnection::wait_handshake()
{
  recv_buffer_.prepare(std::min(recv_buffer_.size(), 1ul << 15));
  assert(state_ == connecting);
  state_ = handshake_wait;
  LOG_DEBUG_F("tcp_connection") << log_id() << " waiting for handshake";
  io_service_.io_tracker_.record_connection(*this, "handshake_wait");
  async_read_until(
    recv_buffer_, '\n', [self = shared_from_this()](const auto& ec, auto bytes_transferred) {
      if (ec || bytes_transferred == 0) {
        self->remove_from_connections();
        return;
      }
      self->handle_handshake();
    });
}

void craft::TcpConnection::start_read()
{
  async_read(
    recv_buffer_,
    [self = shared_from_this()](const auto& ec, size_t bytes_transferred) {
      return self->read_completion_condition(ec, bytes_transferred);
    },
    [self = shared_from_this()](const auto& ec, size_t bytes_transferred) {
      self->read_handler(ec, bytes_transferred);
    });
}

craft::ConstBufferSequence make_buffers(craft::TcpConnection& connection,
const craft::Id& target, craft::MessageFrame::Type type,
const std::shared_ptr<const craft::Buffer>& data)
{
  assert(type == craft::MessageFrame::Type::rpc
    || type == craft::MessageFrame::Type::keepalive
    || type == craft::MessageFrame::Type::internal_rpc
    || type == craft::MessageFrame::Type::relayed_broadcast);
  craft::MessageFrame header;
  header.size = static_cast<uint32_t>(data->size());
  header.target = target;
  header.type = type;
  craft::crc32c crc32c;
  crc32c.process_bytes(data->data(), data->size());
  header.crc = crc32c.checksum();

  /* Pushes header and data pointer into write queue */
  const auto& bufs = connection.push_back(header, data);
  craft::ConstBufferSequence cbs;
  cbs.append({
    reinterpret_cast<const craft::Byte*>(bufs.first.data()),
    bufs.first.size() });
  cbs.append({bufs.second->data(), bufs.second->size()});
  return cbs;
}

int craft::TcpConnection::send_handshake(const std::string& handshake)
{
  assert(state_ == connecting);
  LOG_DEBUG_F("tcp_connection")
    << log_id() << " send handshake to: " << remote_address_;
  std::string extended_handshake = handshake;
  extended_handshake += "?v=1";
  auto cluster_name = io_service_.get_cluster_name();
  if (cluster_name) {
    extended_handshake += "&cluster_name=" + *cluster_name;
  }
  initial_rest_call_ = extended_handshake;
  const std::string handshake_w_endl { extended_handshake + '\n' };
  pending_handshake_ = std::make_shared<const Buffer>(
    handshake_w_endl.begin(), handshake_w_endl.end());
  ConstBuffer buf { pending_handshake_->data(), pending_handshake_->size() };
  async_write(buf, [self = shared_from_this()](const auto& ec, auto) {
    LOG_DEBUG_F("tcp_connection") << self->log_id() << " handshake sent " << ec.message();
    if (ec) {
      LOG_DEBUG_F("tcp_connection") << self->log_id() << " handshake send failed " << ec.message();
      return;
    }
    self->handle_handshake_sent();
  });
  return 0;
}

void craft::TcpConnection::handle_handshake_sent()
{
  state_ = handshake_sent;
  pending_handshake_ = nullptr;
  io_service_.io_tracker_.record_connection(*this, "handshake_sent");
  async_read_until(
    recv_buffer_, '\n', [self = shared_from_this()](const auto& ec, auto bytes_transferred) {
      if (ec || bytes_transferred == 0) {
        self->remove_from_connections();
        return;
      }
      self->handle_handshake_response();
    });
}

void craft::TcpConnection::become_established()
{
  // Server side goes from handshake_wait to established, client side
  // from handshake_sent.
  LOG_DEBUG_F("tcp_connection")
    << log_id() << " become " << state_str(state_) << " -> established";
  assert(state_ == handshake_wait || state_ == handshake_sent);

  io_service_.io_tracker_.record_connection(*this, "established");

  state_ = established;
  parser_ = rpc_parser_.get();
  /* The connection is moved out of pending_connections_ in update_services()
   * just before it is inserted into connections_. Removing it here would
   * leave a window — between this point and the peer's first keepalive —
   * where cluster_connect() can find it in neither map and create a
   * duplicate outgoing connection. */
}

std::shared_ptr<craft::IoService::connection_handle>
craft::TcpConnection::convert_to_connection_handle()
{
  LOG_DEBUG_F("tcp_connection")
    << log_id() << " returning connection handle";
  auto connection_handle
    = craft::ClusterIoService::make_connection_handle(io_service_, *this);
  keepalive_timer_->cancel();
  remove_from_pending();
  remove_from_connections();
  return connection_handle;
}

void craft::TcpConnection::update_services(const ServiceList& services)
{
  if (connections_ == nullptr) {
    /* The connection has been removed from the list of established connections.
     */
    return;
  }

  /* Move out of pending_connections_ atomically with the first
   * connections_->insert() below. See become_established() for context. */
  remove_from_pending();

  /* Subset of services that are new for this connection. The
   * duplicate-connection policy is consulted on this set before
   * any map mutation; if it admits, the entries are inserted. */
  ServiceList new_services;
  for (const auto& s : services) {
    if (services_.find(s) == services_.end()) {
      new_services.insert(s);
    }
  }

  if (! new_services.empty()) {
    /* `connections_` (member) points at whichever EstablishedMap
     * in the IO service this connection lives in:
     * ClusterIoServiceImpl::connections_ for locally-initiated
     * TCPs, ClusterIoServiceImpl::accepted_ for accepted TCPs. */
    const bool is_outbound = (connections_ == &io_service_.connections_);
    auto resolution
      = io_service_.resolve_duplicate(new_services, is_outbound);
    if (! resolution.admit) {
      /* The policy rejected this connection. close() tears down
       * the TCP; nothing has been inserted into the established
       * map, so notify_removed runs against an empty services_
       * and no on_disconnect fires. */
      close();
      return;
    }
    for (const auto& s : new_services) {
      connections_->insert({s.id(), shared_from_this()});
    }
    /* services_ must reflect the new set before closing any
     * displaced connections, so the sibling-by-service-id check
     * in notify_removed sees this connection as a sibling and
     * suppresses on_disconnect for services it now re-provides. */
    services_ = services;
    for (auto& displaced : resolution.displaced) {
      displaced->close();
    }
  } else {
    services_ = services;
    return;
  }

  io_service_.handlers_.for_each_connection_handler(
    [this](const std::shared_ptr<IoServiceConnectionHandler>& handler) {
      handler->on_connect(services_);
    });
  io_service_.io_tracker_.record_connection(
    *this, "services_updated", services_);

  /* Update routing information for new services */
  for (const auto& service : new_services)
  {
    SegmentRouter& router= io_service_.get_segment_router();
    router.update_peer(service.id(),
                       service.segment_id(),
                       service.type());
  }
}

void craft::TcpConnection::handle_keepalive(
  const std::shared_ptr<const Buffer>& buf)
{
  LOG_DEBUG_F("tcp_connection") << log_id() << " recv keepalive";
  ServiceList services;
  handlers_.clear();
  try {
    handle_helper<craftp::Keepalive>(*buf,
      [this, &services](const auto& reader) {
        services.read_capnp(reader.getServices());
        auto handlers = reader.getHandlers();
        for (auto handler : handlers) {
          handlers_.insert(std::make_pair(read_id(handler.getId()),
            static_cast<Rpc::type_id>(handler.getType())));
        }
      });
  } catch (const std::exception& e) {
    /* Any validation failure while deserializing untrusted peer
     * input. Drop the connection rather than let the exception
     * unwind out of the asio read callback and kill the io thread. */
    log_warning() << log_id() << " malformed keepalive, closing connection: "
                  << e.what();
    remove_from_connections();
    return;
  }
  LOG_DEBUG_F("tcp_connection") << log_id() << " received services: " << services;
  LOG_DEBUG_F("tcp_connection") << log_id() << " received handlers: " << handlers_.size();
  for (const auto& s : handlers_) {
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " handler: " << s.first << " " << s.second << "("
      << Rpc::type_str(s.second) << ")";
  }
  if (state_ != established) {
    become_established();
  }
  update_services(services);
}

void craft::TcpConnection::keepalive(bool force)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (pending_handshake_) {
    LOG_DEBUG_F("tcp_connection") << log_id() << " keepalive pending handshake";
    return;
  }
  if (!messages_.empty()) {
    LOG_DEBUG_F("tcp_connection") << log_id() << " keepalive pending messages";
    if (!force) {
      return;
    }
  }
  try {
    LOG_DEBUG_F("tcp_connection") << log_id() << " send keepalive";
    auto data = craft::make_buffer();
    BufferOutputStream os { *data };
    packed_write_helper<craftp::Keepalive>(os, [this](auto& builder) {
      auto services_builder = builder.initServices();
      io_service_.services().write_capnp(services_builder);
      const auto handlers = io_service_.rpc_dispatch_.handlers();
      capnp::uint idx = 0;
      auto handlers_builder
        = builder.initHandlers(static_cast<capnp::uint>(handlers.size()));
      LOG_DEBUG_F("tcp_connection") << log_id() << " sending handlers: " << handlers.size();
      for (const auto& handler : handlers) {
        auto handler_builder = handlers_builder[idx++];
        handler_builder.setId(id_reader(handler.first.first));
        handler_builder.setType(handler.first.second);
      }
    });
    auto cbs
      = ::make_buffers(*this, Id::nil(), MessageFrame::Type::keepalive, data);
    if (messages_.size() == 1) {
      async_write(cbs,
        [self = shared_from_this()](const auto& ec, auto bytes_transferred) {
          self->write_handler(ec, bytes_transferred);
        });
    }
  } catch (const boost::system::system_error& e) {
    assert(0);
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " keepalive remove connection: " << e.what();
    remove_from_connections();
  }
}

int craft::TcpConnection::send_handshake_response(const std::string& str, bool success)
{
  LOG_DEBUG_F("tcp_connection") << log_id() << " send_handshake_response" ;
  pending_handshake_ = std::make_shared<const Buffer>(str.begin(), str.end());
  ConstBuffer buf { pending_handshake_->data(), pending_handshake_->size() };
  async_write(buf,
    [self = shared_from_this(), success](
      const auto& ec, [[maybe_unused]] auto bytes_transferred) {
      if (ec) {
        LOG_DEBUG_F("tcp_connection")
          << self->log_id() << " send_handshake_response failed " << ec;
        return;
      }
      LOG_DEBUG_F("tcp_connection") << self->log_id() <<  " send_handshake_response write handler";
      assert(bytes_transferred == self->pending_handshake_->size());
      self->pending_handshake_ = nullptr;
      /* Start reads from socket only if the handshake response denotes success.
       * Otherwise wait for the peer to close the connection or connection to
       * time out. */
      if (success) {
        self->start_read();
        self->keepalive();
      }
    });
  return 0;
}

void craft::TcpConnection::async_send(const Id& id,
  const std::shared_ptr<const Buffer>& buffer, MessageFrame::Type message_type)
{
  // TODO: Always queue and post write request. This way buffers will
  // be batched automatically.
  std::lock_guard<std::mutex> lock(mutex_);
  if (messages_.size() >= 100 * 1024) {
    craft::log_warn() << "Run out of buffer space " << log_id();
    throw NoBufferSpaceError();
  }
  const bool first_message = messages_.empty();
  ::make_buffers(*this, id, message_type, buffer);
  if (first_message) {
    /* Deferring the send batches multiple messages into a single write, which
     * lowers system call overhead on TCP/SSL connections. For UNIX sockets the
     * batching gains are small while the post adds latency (the write may be
     * queued behind other operations in the event loop), so send directly. */
    if (is_unix()) {
      send_pending_messages();
    } else {
      io_service_.post([self = shared_from_this()](const auto& ec) {
        if (ec)
          return;
        self->send_pending_messages();
      });
    }
  }
}

void craft::TcpConnection::read_handler(
  const ErrorCode& ec, size_t bytes_transferred)
{
  LOG_DEBUG_F("tcp_connection")
    << log_id() << " read_handler " << ec << " recv_buffer size "
    << recv_buffer_.size() << " bytes_transferred " << bytes_transferred;
  if (ec || bytes_transferred == 0) {
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " closing from read_handler: ec " << ec << ", bytes transferred: " << bytes_transferred;
    remove_from_connections();
    close();
    return;
  }

  timestamp_ = ClockSource::now();
  io_service_.stats.bytes_received += bytes_transferred;

  runtime_assert(recv_buffer_.size() >= bytes_transferred);
  do {
    SerializedMessageFrame frame_bytes;
    boost::asio::buffer_copy(
      boost::asio::mutable_buffer(frame_bytes.data(), frame_bytes.size()),
      recv_buffer_.data());
    craft::MessageFrame header;
    if (!deserialize_message_frame(frame_bytes.data(), header)) {
      log_warning() << "frame crc mismatch, closing connection";
      remove_from_connections();
      return;
    }
    if (header.version != 1) {
      log_warning() << "unsupported message frame version: " << header.version;
      remove_from_connections();
      return;
    }
    size_t size(header.size);
    if (recv_buffer_.size() < size + frame_bytes.size()) {
      start_read();
      return;
    }

    recv_buffer_.consume(frame_bytes.size());
    auto bufs { recv_buffer_.data() };
    auto buffer { craft::make_buffer(boost::asio::buffers_begin(bufs),
      boost::asio::buffers_begin(bufs) + static_cast<std::ptrdiff_t>(size)) };
    recv_buffer_.consume(size);
    craft::crc32c crc32c;
    crc32c.process_bytes(buffer->data(), size);
    auto checksum(crc32c.checksum());
    if (checksum != header.crc) {
      log_warning() << "crc mismatch, closing connection";
      LOG_DEBUG_F("tcp_connection")
        << log_id() << " read handler crc mismatch: " << ec;
      remove_from_connections();
      return;
    }
    if (header.type == MessageFrame::Type::keepalive) {
      handle_keepalive(buffer);
    } else if (header.type == MessageFrame::Type::relayed_broadcast) {
      handle_relayed_broadcast(buffer);
    } else if (int ret = parser_->parse_and_enqueue(*this, buffer,
                 io_service_.rpc_reader_, header.target, header.type)) {
      LOG_DEBUG_F("tcp_connection")
        << log_id() << " read handler connection error: " << ret;
      remove_from_connections();
      return;
    }
  } while (recv_buffer_.size() >= sizeof(craft::MessageFrame));
  parser_->dispatch(*this);
  start_read();
}

size_t craft::TcpConnection::read_completion_condition(
  const ErrorCode& ec, size_t bytes_transferred)
{
  if (!ec) {
    runtime_assert_msg(recv_buffer_.size() >= bytes_transferred,
      "recv_buffer_.size() " << recv_buffer_.size() << " < "
                             << bytes_transferred);
    if (recv_buffer_.size() >= sizeof(craft::MessageFrame)) {
      SerializedMessageFrame frame_bytes;
      boost::asio::buffer_copy(
        boost::asio::mutable_buffer(frame_bytes.data(), frame_bytes.size()),
        recv_buffer_.data());
      craft::MessageFrame header;
      if (!deserialize_message_frame(frame_bytes.data(), header)) {
        /* Bad frame CRC. Complete the read immediately so the read
         * handler can detect the error and close the connection;
         * trusting `size` here would be unsafe. */
        return 0;
      }
      size_t size(header.size);
      if (recv_buffer_.size() >= size + frame_bytes.size()) {
        return 0;
      } else {
        return (size + sizeof(header) - recv_buffer_.size());
      }
    } else {
      return recv_buffer_.max_size();
    }
  } else {
    LOG_DEBUG_F("tcp_connection")
      << log_id() << " read completion condition connection error: " << ec;
    remove_from_connections();
    return 0;
  }
}

const std::pair<craft::TcpConnection::SerializedMessageFrame,
  std::shared_ptr<const craft::Buffer>>&
craft::TcpConnection::push_back(
  const craft::MessageFrame& header, const std::shared_ptr<const Buffer>& data)
{
  SerializedMessageFrame frame_bytes;
  serialize_message_frame(header, frame_bytes.data());
  messages_.push_back(std::make_pair(frame_bytes, data));
  buffered_bytes_ += frame_bytes.size() + data->size();
  notify_send_buffer_size();
  return messages_.back();
}

void craft::TcpConnection::pop_front()
{
  buffered_bytes_
    -= sizeof(craft::MessageFrame) + messages_.front().second->size();
  notify_send_buffer_size();
  messages_.pop_front();
}

craft::Ptree craft::TcpConnection::as_ptree() const
{
  Ptree node;
  node.put("state", state_str(state_));
  node.put("local_address", local_address_.to_string());
  node.put("remote_address", remote_address_.to_string());
  if (timestamp_.time_since_epoch().count() != 0) {
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
                       ClockSource::now() - timestamp_)
                       .count();
    node.put("last_activity_ms_ago", age);
  }
  if (state_ == established) {
    if (! initial_rest_call_.empty()) {
      node.put("initial_rest_call", initial_rest_call_);
    }
    Ptree services;
    for (const auto& s : services_) {
      Ptree entry;
      entry.put("id", s.id().to_string());
      entry.put("type", s.type());
      entry.put("address", s.address().to_string());
      entry.put("local", s.local());
      services.push_back(std::make_pair("", entry));
    }
    node.add_child("services", services);
    Ptree handlers;
    for (const auto& h : handlers_) {
      Ptree entry;
      entry.put("id", h.first.to_string());
      entry.put("type_str", Rpc::type_str(h.second));
      handlers.push_back(std::make_pair("", entry));
    }
    node.add_child("remote_handlers", handlers);
  }
  return node;
}

void craft::TcpConnection::handle_relayed_broadcast(
  const std::shared_ptr<const Buffer>& buf)
{
  LOG_DEBUG_F("tcp_connection") << log_id() << " recv relayed broadcast";
  try {
    handle_helper<craftp::RelayedBroadcast>(*buf,
      [this](const auto& reader) {
        craft::MessageFrame::Type type= static_cast<craft::MessageFrame::Type>(reader.getFrameType());
        assert(type == craft::MessageFrame::Type::rpc ||
               type == craft::MessageFrame::Type::internal_rpc);
        if (type != craft::MessageFrame::Type::rpc &&
            type != craft::MessageFrame::Type::internal_rpc) {
            craft::log_warn() << "MessageFrameType incorrect " << log_id()
                              << type;
            return; // Can we do better ?
        }

        auto rpc_reader= reader.getPayload();
        auto buf = std::make_shared<craft::Buffer>(read_data(rpc_reader));
        auto targets = reader.getTargets();
        SegmentRouter& router= io_service_.get_segment_router();
        IoService::broadcast_group rbgroup;
        for (const auto& target : targets) {
          craft::Id target_id= read_id(target);
          // A representative may appear as a target for itself; accept
          // locally registered targets unconditionally, since they are
          // by definition in this node's segment.
          if (io_service_.has_local_target(target_id)) {
            rbgroup.insert(target_id);
            continue;
          }
          auto peer_info = router.get_peer_info(target_id);
          if (!peer_info || peer_info->segment_id != router.get_segment_id()) {
            // Target not in peers_ at all / not in local segment
            router.increment_dropped_local_segment();
            if (peer_info) {
              LOG_DEBUG_F("tcp_connection") << log_id()
                                            << " dropped relayed broadcast to: "
                                            << *peer_info;
            }
            continue;
          }
          rbgroup.insert(target_id);
        }
        io_service_.relayed_broadcast(type, buf, rbgroup);
    });
  } catch (const boost::system::system_error& e) {
    LOG_DEBUG_F("tcp_connection") << log_id() << " relayed broadcast: " << e.what();
    remove_from_connections();
  } catch (const std::exception& e) {
    /* Any validation failure while deserializing untrusted peer
     * input. Drop the connection rather than let the exception
     * unwind out of the asio read callback. */
    log_warning() << log_id() << " malformed relayed broadcast, closing connection: "
                  << e.what();
    remove_from_connections();
  }
}
