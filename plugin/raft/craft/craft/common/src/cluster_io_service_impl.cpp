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
  Connection Lifetime:
  ====================

  Connected and accepted are first placed into respective
  pending_connections_ and pending_accepted_ lists. They remain
  on those lists until the initial handshake is over, after which
  the connections are moved to connections and accepted lists.
*/

#include "cluster_io_service_impl.hpp"

#include "craft/capnp_helpers.hpp"
#include "craft/io_service.hpp"
#include "craft/ptree.hpp"
#include "runtime_assert.hpp"

#include <boost/asio/placeholders.hpp>
#include <boost/exception/diagnostic_information.hpp>

std::shared_ptr<craft::TcpConnection>
craft::ClusterIoServiceImpl::find_connection(const Id& id)
{
  std::array<std::pair<TcpConnection*, unsigned short>, 2> found {
    { std::make_pair( nullptr, 0 ), std::make_pair( nullptr, 0 ) }
  };
  auto i = connections_.find(id);
  if (i != connections_.end()) {
    found[0].first = i->second.get();
    found[0].second = i->second->local_address().port();
  }
  i = accepted_.find(id);
  if (i != accepted_.end()) {
    found[1].first = i->second.get();
    found[1].second = i->second->remote_address().port();
  }

  /* Use higher port number to select the common TCP stream to use.
     TODO: Figure out a better way to select common stream, using ports
     have rather high probability to end up using different streams.
   */
  auto it = std::max_element(found.begin(), found.end(),
    [](auto left, auto right) { return left.second < right.second; });

  return it->first ? it->first->shared_from_this()
                              : std::shared_ptr<TcpConnection>();
}

std::shared_ptr<craft::TcpConnection>
craft::ClusterIoServiceImpl::find_connection(const Address& address)
{
  auto i = std::find_if(
    connections_.begin(), connections_.end(), [&address](const auto& value) {
      return value.second->remote_address() == address;
    });
  if (i != connections_.end()) {
    return i->second;
  }
  return nullptr;
}

std::shared_ptr<craft::TcpConnection>
craft::ClusterIoServiceImpl::find_best_connection(
  const Id& target_id, craft::Rpc::type_id rpc_type)
{
  std::shared_ptr<TcpConnection> best_connection = nullptr;

  // Check connections_ first
  auto range = connections_.equal_range(target_id);
  for (auto it = range.first; it != range.second; ++it) {
    if (!it->second->forwards_to(target_id, rpc_type)) {
      continue;
    }

    if (!best_connection) {
      best_connection = it->second;
    } else {
      // Prefer Unix socket connections over network connections
      bool current_is_unix
        = (it->second->remote_address().type() == Address::Type::unix_socket);
      bool best_is_unix = (best_connection->remote_address().type()
        == Address::Type::unix_socket);

      if (current_is_unix && !best_is_unix) {
        best_connection = it->second;
      }
      // If both are the same type, keep the first one (no change needed)
    }
  }

  // If no connection found in connections_, check accepted_
  if (!best_connection) {
    range = accepted_.equal_range(target_id);
    for (auto it = range.first; it != range.second; ++it) {
      if (!it->second->forwards_to(target_id, rpc_type)) {
        continue;
      }

      if (!best_connection) {
        best_connection = it->second;
      } else {
        // Prefer Unix socket connections over network connections
        bool current_is_unix
          = (it->second->remote_address().type() == Address::Type::unix_socket);
        bool best_is_unix = (best_connection->remote_address().type()
          == Address::Type::unix_socket);

        if (current_is_unix && !best_is_unix) {
          best_connection = it->second;
        }
        // If both are the same type, keep the first one (no change needed)
      }
    }
  }

  if (!best_connection) {
    LOG_DEBUG_F("cluster_io_service")
      << "No connection found for " << target_id << " " << rpc_type;
  }

  return best_connection;
}

void craft::ClusterIoServiceImpl::broadcast(
  const std::shared_ptr<const Rpc>& rpc,
  const IoService::broadcast_group& targets)
{
  record_history(rpc);
  auto buf = std::make_shared<Buffer>();
  rpc->write_buffer(*buf);

  MessageFrame::Type message_type = rpc->message_frame_type();

  for (const auto& target_id : targets) {
    if (post_local(target_id, rpc)) {
      continue;
    }

    auto best_connection = find_best_connection(target_id, rpc->type());
    if (best_connection) {
      best_connection->async_send(target_id, buf, message_type);
      notify_observers([&rpc, &target_id, &buf](auto obs) {
        obs->notify_rpc_send(rpc, target_id, buf->size() + sizeof(MessageFrame));
      });
    }
  }
}

void craft::ClusterIoServiceImpl::relayed_broadcast(
  const craft::MessageFrame::Type type,
  const std::shared_ptr<const Buffer>& buf,
  const IoService::broadcast_group& relayed_targets)
{
  auto rpc = rpc_reader_.read(*buf, type);
  if (!rpc) {
    LOG_DEBUG_F("relayed_broadcast")
        << "no rpc_reader for type "
        << type << ", dropping targets";
    return;
  }

  for (const auto& target_id : relayed_targets) {
    // If this node is the target (e.g. the representative is also in
    // the relay target list), deliver locally instead of sending the
    // frame back to ourselves.
    if (post_local(target_id, rpc)) {
      continue;
    }
    auto best_connection = find_best_connection(target_id, rpc->type());
    if (best_connection) {
      LOG_DEBUG_F("relayed_broadcast") << target_id << " " << rpc->type();
      best_connection->async_send(target_id, buf, type);
      notify_observers([&rpc, &target_id, &buf](auto obs) {
        obs->notify_rpc_send(rpc, target_id, buf->size() + sizeof(MessageFrame));
      });
    } else {
      SegmentRouter& router= get_segment_router();
      router.increment_dropped_no_connection();
      LOG_DEBUG_F("relayed_broadcast")
        << "no connection to target "
        << target_id << ", dropping relayed target";
    }
  }
}

void craft::ClusterIoServiceImpl::send_relayed_broadcast(
  const std::shared_ptr<const craft::Rpc>& rpc,
  const Id& representative,
  const IoService::broadcast_group& targets)
{
  if (targets.empty()) {
    return;
  }
  record_history(rpc);

  // Serialize the original rpc payload.
  Buffer payload;
  rpc->write_buffer(payload);

  // Build the RelayedBroadcast envelope carrying the payload and the
  // list of final targets to deliver to (including the representative
  // itself, which delivers locally on receipt).
  auto envelope = craft::make_buffer();
  BufferOutputStream os { *envelope };
  MessageFrame::Type inner_type = rpc->message_frame_type();
  packed_write_helper<craftp::RelayedBroadcast>(
    os, [&](auto& builder) {
      builder.setFrameType(static_cast<uint8_t>(inner_type));
      builder.setPayload(
        data_reader(ConstBuffer { payload.data(), payload.size() }));
      auto targets_builder
        = builder.initTargets(static_cast<capnp::uint>(targets.size()));
      capnp::uint idx = 0;
      for (const auto& target : targets) {
        targets_builder.set(idx++, id_reader(target));
      }
    });

  auto best_connection = find_best_connection(representative, rpc->type());
  if (!best_connection) {
    LOG_DEBUG_F("cluster_io_service")
      << "send_relayed_broadcast: no connection to representative "
      << representative << ", dropping " << targets.size() << " relayed targets";
    return;
  }
  LOG_DEBUG_F("cluster_io_service")
    << "send_relayed_broadcast: representative=" << representative
    << " targets=" << targets.size() << " rpc=" << rpc->type();
  best_connection->async_send(
    representative, envelope, MessageFrame::Type::relayed_broadcast);
  notify_observers([&rpc, &representative, &envelope](auto obs) {
    obs->notify_rpc_send(
      rpc, representative, envelope->size() + sizeof(MessageFrame));
  });
}

bool craft::ClusterIoServiceImpl::has_local_target(const Id& id) const
{
  for (const auto& entry : targets_) {
    if (entry.first == id) {
      return true;
    }
  }
  return false;
}

void craft::ClusterIoServiceImpl::broadcast_to_target_type(
  const std::shared_ptr<const Rpc>& rpc, const std::string& target_type)
{
  record_history(rpc);
  auto buf = std::make_shared<Buffer>();
  rpc->write_buffer(*buf);

  MessageFrame::Type message_type = rpc->message_frame_type();

  std::set<Id> sent_targets;

  for (const auto& target_pair : targets_) {
    if (target_pair.second == target_type) {
      const Id& target_id = target_pair.first;
      if (sent_targets.insert(target_id).second) {
        post_local(target_id, rpc);
      }
    }
  }

  auto send_to_connection = [&](const auto& connection) {
    for (const auto& service : connection->services()) {
      if (service.type() == target_type) {
        const Id& target_id = service.id();
        if (sent_targets.insert(target_id).second) {
          connection->async_send(target_id, buf, message_type);
          notify_observers([&rpc, &target_id, &buf](auto obs) {
            obs->notify_rpc_send(
              rpc, target_id, buf->size() + sizeof(MessageFrame));
          });
        }
      }
    }
  };

  for (const auto& conn_pair : connections_) {
    send_to_connection(conn_pair.second);
  }
  for (const auto& conn_pair : accepted_) {
    send_to_connection(conn_pair.second);
  }
}

void craft::ClusterIoServiceImpl::send(
  const std::shared_ptr<const Rpc>& rpc, const Id& id)
{
  if (post_local(id, rpc)) {
    return;
  }

  auto best_connection = find_best_connection(id, rpc->type());
  if (!best_connection) {
    throw NotConnectedError();
  }
  record_history(rpc);
  auto buf = std::make_shared<Buffer>();
  rpc->write_buffer(*buf);

  MessageFrame::Type message_type = rpc->message_frame_type();

  best_connection->async_send(id, buf, message_type);
  notify_observers([&rpc, &id, &buf](auto obs) {
    obs->notify_rpc_send(rpc, id, buf->size() + sizeof(MessageFrame));
  });
}

void craft::ClusterIoServiceImpl::close_all_connections()
{
  while (! pending_accepted_.empty()) {
    auto it = pending_accepted_.begin();
    it->second->close();
  }
  while (! accepted_.empty()) {
    auto it = accepted_.begin();
    it->second->close();
  }
  while (! pending_connections_.empty()) {
    auto it = pending_connections_.begin();
    it->second->close();
  }
  while (! connections_.empty()) {
    auto it = connections_.begin();
    it->second->close();
  }
}

class deadline_timer_impl
  : public craft::IoService::deadline_timer,
    public std::enable_shared_from_this<deadline_timer_impl> {
public:
  deadline_timer_impl(craft::ClusterIoServiceImpl& io_service, const char* name)
    : deadline_timer { name }
    , io_service_ { io_service }
    , native_ { io_service_.native() }
  {
  }
  // deadline_timer_impl(deadline_timer_impl&&) = default;
  ~deadline_timer_impl() override = default;
  size_t do_expires_from_now(std::chrono::microseconds duration) override
  {
    size_t ret = native_.expires_from_now(duration);
    NLOG_DEBUG_F(name(), "dlt") << this
      << " expires_from_now " << duration.count() << "us ret " << ret;
    return ret;
  }
  void async_wait(std::function<void()> handler) override
  {
    NLOG_DEBUG_F(name(), "dlt") << this << " async_wait";
    // Sanity check to catch undefined handler. This will throw
    // in any case when called from ASIO, better to catch early
    // to get better stack traces.
    runtime_assert(handler);
    native_.async_wait(
      [handler = std::move(handler), self = shared_from_this()](auto ec) {
        NLOG_DEBUG_F(self->name(), "dlt") << self << " handler " << ec;
        if (!ec)
          handler();
      });
  }
  size_t cancel() override {
    NLOG_DEBUG_F(name(), "dlt") << this << " cancel";
    return native_.cancel();
  }

  craft::Clock::time_point expires_at() const override
  {
    return native_.expires_at();
  }

private:
  craft::ClusterIoServiceImpl& io_service_;
  craft::DeadlineTimer native_;
};

craft::ClusterIoServiceImpl::~ClusterIoServiceImpl()
{
  close_all_connections();
  handlers_.clear();
  close();
}

std::shared_ptr<craft::IoService::deadline_timer>
craft::ClusterIoServiceImpl::make_deadline_timer(const char* name)
{
  return std::make_shared<deadline_timer_impl>(*this, name);
}

void craft::ClusterIoServiceImpl::accept_handler(
  std::shared_ptr<TcpConnection> connection, AcceptorInfo* acceptor_info)
try {
  // We should be the only owner of the connection right now,
  // so that it's closed immediately when we return early from
  // the accept handler.
  assert(connection.use_count() == 1);

  if (isolated_) {
    if (acceptor_info) {
      start_accept(*acceptor_info);
    } else {
      start_accept();
    }
    return;
  }
  connection->assign_addresses();
  if (!accept_filter_(connection->remote_address())) {
    craft::log_warn() << "Accept rejected by allowlist: " << connection->log_id();
    if (acceptor_info) {
      start_accept(*acceptor_info);
    } else {
      start_accept();
    }
    return;
  }
  connection->notify_accepted();
  connection->start_keepalive_timer();
  LOG_DEBUG_F("tcp_connection")
    << connection->log_id() << " accepted: " << connection->remote_address();

  connection->wait_accepted([connection](const auto& erc) {
    if (erc) {
      LOG_DEBUG_F("tcp_connection")
        << connection->log_id() << " wait for accept failed " << erc << " " << erc.message();
      // A refused handshake closes now, not at the keepalive timeout.
      connection->close();
      return;
    }
    connection->wait_handshake();
  });
  // Connections for which we don't know peer id or which are
  // point to point connections.
  std::lock_guard<std::mutex> lock(mutex_);
  pending_accepted_.insert(
    std::make_pair(connection->remote_address(), connection));

  // Restart accept only on the specific acceptor that handled this connection
  if (acceptor_info) {
    start_accept(*acceptor_info);
  } else {
    start_accept(); // Fallback for legacy code paths
  }
}
catch (const boost::exception& e)
{
  craft::log_warn() << "Failed to handle accepted connection: "
                    << boost::diagnostic_information(e);
  if (acceptor_info) {
    start_accept(*acceptor_info);
  } else {
    start_accept();
  }
}
catch (const std::exception& e)
{
  craft::log_warn() << "Failed to handle accepted connection: " << e.what();
  if (acceptor_info) {
    start_accept(*acceptor_info);
  } else {
    start_accept();
  }
}

void craft::ClusterIoServiceImpl::start_accept()
{
  for (auto& acceptor_info : acceptors_) {
    start_accept(*acceptor_info);
  }
}

void craft::ClusterIoServiceImpl::start_accept(AcceptorInfo& acceptor_info)
{
  acceptor_info.acceptor.async_wait(acceptor_info.acceptor.wait_read,
    [this, &acceptor_info](const auto& ec) {
      if (ec) {
        CRAFT_RUNTIME_ERROR("Accept failed: "
                          << boost::diagnostic_information(ec));
      }
      do_accept(acceptor_info);
    });
}
void craft::ClusterIoServiceImpl::do_accept(AcceptorInfo& acceptor_info)
{
  auto stream = acceptor_info.stream_acceptor->accept();
  if (!stream) {
    start_accept(acceptor_info);
    return;
  }
  auto connection
    = std::make_shared<TcpConnection>(*this, &pending_accepted_, &accepted_);
  connection->assign(std::move(stream));
  accept_handler(std::move(connection), &acceptor_info);
}

void craft::ClusterIoServiceImpl::listen(const Address& address)
{
  LOG_DEBUG_F("cluster_io_service") << "io service listening to: " << address;
  try {
    // Check if we're already listening on this actual bound address
    if (!(address.type() == Address::Type::network && address.port() == 0)) {
      for (const auto& acceptor_info : acceptors_) {
        if (acceptor_info->listen_address == address) {
          LOG_DEBUG_F("cluster_io_service")
            << "Already listening on: " << address;
          return;
        }
      }
    }

    // Use TCP factory for Unix domain sockets, TLS factory for network sockets
    std::unique_ptr<ClusterIoStreamAcceptor> stream_acceptor;
    if (address.type() == Address::Type::unix_socket) {
      stream_acceptor = tcp_factory_.listen(address);
    } else {
      stream_acceptor = stream_factory_.listen(address);
    }

    if (!stream_acceptor) {
      CRAFT_RUNTIME_ERROR("Failed to listen at " << address);
    }

    // Get the actual bound address (important for port 0 case)
    auto bound_address_opt = stream_acceptor->listen_address();
    if (!bound_address_opt) {
      CRAFT_RUNTIME_ERROR("Failed to get listen address for " << address);
    }
    Address bound_address = *bound_address_opt;

    // Create new acceptor info with the actual bound address
    auto acceptor_info
      = std::make_unique<AcceptorInfo>(io_service_, bound_address);
    acceptor_info->stream_acceptor = std::move(stream_acceptor);

    // Assign the acceptor
    LOG_DEBUG_F("cluster_io_service")
      << "assign boost fd=" << acceptor_info->stream_acceptor->native().get()
      << " to " << address;
    int protocol = acceptor_info->stream_acceptor->protocol();
    if (protocol == AF_INET || protocol == AF_INET6) {
      acceptor_info->acceptor.assign(
        protocol_from_system_type(protocol),
        acceptor_info->stream_acceptor->native().get());
    } else if (protocol == AF_UNIX) {
      acceptor_info->acceptor.assign(
        boost::asio::local::stream_protocol(),
        acceptor_info->stream_acceptor->native().get());
    } else {
      CRAFT_RUNTIME_ERROR("Unsupported protocol type in acceptor assignment: " << protocol);
    }

    // Notify handlers with the actual bound address
    handlers_.for_each_connection_handler(
      [&bound_address](
        const std::shared_ptr<IoServiceConnectionHandler>& handler) {
        std::ostringstream os;
        os << "Listening: " << bound_address;
        handler->on_event(os.str());
      });

    // Start accepting on this new acceptor
    start_accept(*acceptor_info);

    craft::log_info() << "Listening on: " << bound_address << " acceptor "
                      << acceptor_info->acceptor.native_handle();

    // Add to our collection
    acceptors_.push_back(std::move(acceptor_info));

  } catch (const boost::system::system_error& e) {
    std::ostringstream oss;
    oss << "caught exception while trying to listen at " << address << ": "
        << e.what();
    log_error("cluster_io_service") << oss.str();
    throw RuntimeError(oss.str());
  }
}

void craft::ClusterIoServiceImpl::close()
try {
  for (auto& acceptor_info : acceptors_) {
    boost::system::error_code ec;
    acceptor_info->acceptor.release(ec);
    if (ec) {
      LOG_DEBUG_F("cluster_io_service")
        << "release on acceptor that is not open: " << ec.message();
    }
  }
  acceptors_.clear();
} catch (const std::exception& e) {
  log_warn() << "Failed to close cluster io service acceptors: " << e.what();
}

craft::Address craft::ClusterIoServiceImpl::listen_address() const
{
  // Return the first listen address if any acceptors exist
  if (!acceptors_.empty() && acceptors_[0]->acceptor.is_open()) {
    return acceptors_[0]->listen_address;
  } else {
    return Address {};
  }
}

std::vector<craft::Address> craft::ClusterIoServiceImpl::listen_addresses() const
{
  std::vector<Address> addresses;
  for (const auto& acceptor_info : acceptors_) {
    if (acceptor_info->acceptor.is_open()) {
      addresses.push_back(acceptor_info->listen_address);
    }
  }
  return addresses;
}

size_t craft::ClusterIoServiceImpl::acceptor_count() const
{
  return acceptors_.size();
}

void craft::ClusterIoServiceImpl::register_handler(
  const std::shared_ptr<IoServiceConnectionHandler>& handler)
{
  handlers_.insert(handler);
}

void craft::ClusterIoServiceImpl::unregister_handler(
  const std::shared_ptr<IoServiceConnectionHandler>& handler)
{
  handlers_.erase(handler);
}

void craft::ClusterIoServiceImpl::register_handler(
  const Id& id, craft::Rpc::type_id type, IoServiceHandler::rpc_handler_func fn)
{
  rpc_dispatch_.register_handler(id, type, fn);
}

void craft::ClusterIoServiceImpl::deregister_handler(
  const Id& id, craft::Rpc::type_id type)
{
  rpc_dispatch_.deregister_handler(id, type);
}

void craft::ClusterIoServiceImpl::register_target(
  const Id& id, const std::string& type)
{
  if (! targets_.insert(std::make_pair(id, type)).second) {
    throw RuntimeError("Target already registered");
  }
  Service service { id, type,
                    advertised_address_ ? *advertised_address_ : listen_address(),
                    true, segment_router_.get_segment_id()};
  post([service = service, this](const auto& ec) {
    if (ec) {
      return;
    }
    ServiceList services { service };
    handlers_.for_each_connection_handler(
      [&services](auto handler) { handler->on_connect(services); });
  });
  std::for_each(connections_.begin(), connections_.end(),
    [](auto connection) { connection.second->keepalive(true); });
}

void craft::ClusterIoServiceImpl::deregister_target(
  const Id& id, const std::string& type)
{
  if (! targets_.erase(std::make_pair(id, type))) {
    throw RuntimeError("Target not registered");
  }
}

void craft::ClusterIoServiceImpl::register_rest(
  const std::string& path, craft::IoService::rest_handler_type handler)
{
  if (rest_.find(path) != rest_.end()) {
    std::ostringstream oss;
    oss << "Rest path " << path << " already registered";
    throw RuntimeError(oss.str());
  }
  rest_.insert(std::make_pair(path, handler));
}

void craft::ClusterIoServiceImpl::deregister_rest(const std::string& path)
{
  if (! rest_.erase(path)) {
    std::ostringstream oss;
    oss << "Rest path " << path << " not registered";
    throw RuntimeError(oss.str());
  }
}

craft::ServiceList craft::ClusterIoServiceImpl::services() const
{
  ServiceList services;
  const Address local_address {
    advertised_address_ ? *advertised_address_ : listen_address() };
  std::for_each(targets_.begin(), targets_.end(),
    [this, &services, &local_address](const auto& value) {
      services.insert(Service(value.first, value.second, local_address, true,
                              segment_router_.get_segment_id()));
    });
  return services;
}

std::shared_ptr<craft::TcpConnection>
craft::ClusterIoServiceImpl::pending_connection(const Address& remote_address)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (isolated_) {
    return std::shared_ptr<TcpConnection>();
  }
  if (pending_connections_.count(remote_address)) {
    return nullptr;
  }
  std::shared_ptr<TcpConnection> ret(std::make_shared<TcpConnection>(
    *this, &pending_connections_, &connections_));
  pending_connections_.insert(std::make_pair(remote_address, ret));
  return ret;
}

craft::ClusterIoServiceImpl::DuplicateResolution
craft::ClusterIoServiceImpl::resolve_duplicate(
  const ServiceList& new_services, bool incoming_is_outbound) const
{
  DuplicateResolution result { true, {} };
  if (! connection_policy_) {
    return result;
  }

  /* Gather overlapping opposite-direction connections. Each
   * EstablishedMap is keyed by service id; the same TcpConnection
   * may be reachable through several keys if it carries multiple
   * services, so we deduplicate by raw pointer identity. */
  const auto& opposite = incoming_is_outbound ? accepted_ : connections_;
  boost::container::small_vector<std::shared_ptr<TcpConnection>, 4> matching;
  ServiceList matching_services;
  for (const auto& s : new_services) {
    auto range = opposite.equal_range(s.id());
    for (auto it = range.first; it != range.second; ++it) {
      const auto& conn = it->second;
      const bool already_seen
        = std::find(matching.begin(), matching.end(), conn) != matching.end();
      if (already_seen) {
        continue;
      }
      matching.push_back(conn);
      for (const auto& cs : conn->services()) {
        matching_services.insert(cs);
      }
    }
  }
  if (matching.empty()) {
    return result;
  }

  switch (connection_policy_->on_new_connection(
    new_services, matching_services, incoming_is_outbound)) {
    case IoServiceConnectionPolicy::Decision::admit:
      break;
    case IoServiceConnectionPolicy::Decision::close_new:
      result.admit = false;
      LOG_DEBUG_F("cluster_io_service")
        << "Duplicate connection detected (" << new_services
        << "); closing new connection";
      break;
    case IoServiceConnectionPolicy::Decision::close_existing:
      LOG_DEBUG_F("cluster_io_service")
        << "Duplicate connection detected (" << new_services
        << "); closing " << matching.size() << " existing "
        << (incoming_is_outbound ? "accepted" : "outbound")
        << " connection(s)";
      result.displaced = std::move(matching);
      break;
  }
  return result;
}

void craft::ClusterIoServiceImpl::register_local_peer()
{

  ServiceList local_services(services());

  for (auto i : local_services) {
    LOG_DEBUG_F("cluster_io_service") << "Registering local service " << i.type()
                                    << " " << i.id() << " " << i.address();
  }
  handlers_.for_each_connection_handler(
    [&local_services](
      const std::shared_ptr<IoServiceConnectionHandler>& handler) {
      handler->on_connect(local_services);
    });
}

/* Return true if the `connections` map contains a connection different
 * from `conn` that has advertized any of the same service as `conn`. */
static bool sibling_alive(
  const craft::TcpConnection::EstablishedMap& connections,
  const craft::TcpConnection* conn)
{
  auto contains_same_service
    = [conn](const craft::TcpConnection::EstablishedMap::value_type& val) {
        if (val.second.get() == conn) {
          // Same connection
          return false;
        }
        for (const auto& s : conn->services()) {
          if (val.second->services().contains(s)) {
            return true;
          }
        }
        return false;
      };
  return std::any_of(connections.begin(), connections.end(), contains_same_service);
}

void craft::ClusterIoServiceImpl::notify_removed(
  const TcpConnection* connection)
{
  /* Suppress on_disconnect whenever the services of the removed
   * connection are still reachable through some other surviving
   * connection. We need to check both accepted_ and connected_
   * sets: Incoming connections are stored into accepted_ and
   * outgoing connections into connected_. If the nodes initiate
   * connections concurrently the sibling connection may be stored
   * in either of these. */
  if (sibling_alive(accepted_, connection)) {
    return;
  }
  if (sibling_alive(connections_, connection)) {
    return;
  }

  handlers_.for_each_connection_handler([connection](const auto& handler) {
    handler->on_disconnect(connection->services());
  });
}

bool craft::ClusterIoServiceImpl::post_local(
  const Id& id, const std::shared_ptr<const Rpc>& rpc)
{
  assert(rpc);
  if (rpc_dispatch_.contains(id, rpc->type())) {
    local_rpc_queue_.push_back(rpc);
    boost::asio::post(io_service_, [this, id]() {
      auto queue = std::exchange(local_rpc_queue_, {});
      std::for_each(queue.begin(), queue.end(),
        [&id, this](auto rpc) {
          notify_observers(
            [&rpc, &id](auto obs) { obs->notify_rpc_send(rpc, id, 0); });
          rpc_dispatch_.deliver(id, rpc);
        });
    });
    return true;
  } else {
    LOG_DEBUG_F("cluster_io_service")
      << "post_local: No rpc_dispatch for target " << id << " rpc_type "
      << rpc->type();
    return false;
  }
}

bool craft::ClusterIoServiceImpl::post(
  std::function<void(const craft::error_code&)> fn)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (io_service_.stopped()) {
    return false;
  }
  const bool post_notification(tasks_.empty());
  tasks_.push_back({std::move(fn), ClockSource::now()});
  if (post_notification) {
    boost::asio::post(io_service_, local_task_completion_handler(*this));
  }
  return true;
}

void craft::ClusterIoServiceImpl::cancel_all()
{
  std::lock_guard<std::mutex> lock(mutex_);
  std::for_each(tasks_.begin(), tasks_.end(), [](const auto& task) {
    task.fn(std::make_error_code(errc::operation_canceled));
  });
  tasks_.clear();
  local_rpc_queue_.clear();
}

void craft::ClusterIoServiceImpl::status_timer_handler()
{
  std::ostringstream oss;
  auto now = ClockSource::now();
  oss << "Services:\n";
  for (auto i : connections_) {
    auto diff(std::chrono::duration_cast<std::chrono::milliseconds>(
      now - i.second->timestamp())
                .count());
    auto width(oss.width());
    oss.width(36);
    oss << i.first;
    oss.width(width);
    oss << " " << i.second->local_address() << " <-> "
        << i.second->remote_address() << " " << diff << "\n";
  }
  LOG_DEBUG_F("cluster_io_service") << oss.str();

  status_timer_->expires_from_now(std::chrono::seconds(5));
  status_timer_->async_wait(
    boost::bind(&craft::ClusterIoServiceImpl::status_timer_handler, this));
}

craft::Ptree craft::ClusterIoServiceImpl::as_ptree() const
{
  Ptree state;

  const auto now = ClockSource::now();
  Ptree post_stats;
  post_stats.put("p50_us",
    std::chrono::duration_cast<std::chrono::microseconds>(
      post_latency_stats_.p50(now)).count());
  post_stats.put("p99_us",
    std::chrono::duration_cast<std::chrono::microseconds>(
      post_latency_stats_.p99(now)).count());
  post_stats.put("p999_us",
    std::chrono::duration_cast<std::chrono::microseconds>(
      post_latency_stats_.p999(now)).count());
  post_stats.put("max_us",
    std::chrono::duration_cast<std::chrono::microseconds>(
      post_latency_stats_.max(now)).count());
  post_stats.put("count", post_latency_stats_.count(now));
  state.add_child("post_latency", post_stats);

  state.add_child("segment_router", segment_router_.as_ptree());

  auto add_connections = [](const auto& map, Ptree& parent,
                            const char* direction) {
    std::set<const TcpConnection*> seen;
    for (const auto& kv : map) {
      const auto* conn = kv.second.get();
      if (! seen.insert(conn).second) {
        continue;
      }
      Ptree entry = conn->as_ptree();
      entry.put("direction", direction);
      parent.push_back(std::make_pair("", entry));
    }
  };

  Ptree pending;
  add_connections(pending_connections_, pending, "outgoing");
  add_connections(pending_accepted_, pending, "incoming");
  state.add_child("pending_connections", pending);

  Ptree established;
  add_connections(connections_, established, "outgoing");
  add_connections(accepted_, established, "incoming");
  state.add_child("established_connections", established);

  return state;
}

void craft::ClusterIoServiceImpl::record_history(
  const std::shared_ptr<const Rpc>& rpc)
{
  io_tracker_.record_rpc(rpc);
}

void craft::ClusterIoServiceImpl::register_status_observer(
  ClusterIoService::StatusObserver* observer)
{
  if (std::find(status_observers_.begin(), status_observers_.end(), observer)
    != status_observers_.end()) {
    throw AlreadyExistsError {};
  }
  status_observers_.push_back(observer);
}

void craft::ClusterIoServiceImpl::deregister_status_observer(
  ClusterIoService::StatusObserver* observer)
{
  auto it
    = std::find(status_observers_.begin(), status_observers_.end(), observer);
  if (it == status_observers_.end()) {
    throw DoesNotExistError {};
  }
  status_observers_.erase(it);
}

void craft::ClusterIoServiceImpl::set_isolated(bool val)
{
  isolated_ = val;
}
