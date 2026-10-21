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

#include "craft/cluster_io_service.hpp"

#include "craft/io_service_connection_policy.hpp"
#include "craft/logger.hpp"
#include "craft/ptree.hpp"

#include "cluster_io_service_impl.hpp"
#include "async_stream_socket.hpp"
#include "craft/segment_router.hpp"

#include "runtime_assert.hpp"

#include "craft/pool_alloc.hpp"

#include "craft/capnp_helpers.hpp"

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/placeholders.hpp>

#include <cerrno>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>

craft::ClusterIoService::address_filter_type
  craft::ClusterIoService::allow_filter
  = [](const craft::Address&) { return true; };

craft::ClusterIoService::ClusterIoService(
  ClusterIoStreamFactory& stream_factory, const RpcReader& reader,
  const ClusterIoServiceParams& params, address_filter_type address_filter,
  const std::string& component)
  : bind_address_(params.bind_address)
  , component_(component.size() ? component + "::io_service" : "io_service")
  , impl_(new ClusterIoServiceImpl(
      stream_factory, reader, params, address_filter, component))
{
}

craft::ClusterIoService::~ClusterIoService()
{
  delete impl_;
}

void craft::ClusterIoService::register_handler(
  const std::shared_ptr<IoServiceConnectionHandler>& handler)
{
  assert(handler);
  impl_->register_handler(handler);
}

void craft::ClusterIoService::unregister_handler(
  const std::shared_ptr<IoServiceConnectionHandler>& handler)
{
  assert(handler);
  impl_->unregister_handler(handler);
}

void craft::ClusterIoService::register_handler(
  const Id& id, craft::Rpc::type_id type, IoServiceHandler::rpc_handler_func fn)
{
  impl_->register_handler(id, type, fn);
}

void craft::ClusterIoService::deregister_handler(
  const Id& id, craft::Rpc::type_id type)
{
  impl_->deregister_handler(id, type);
}

void craft::ClusterIoService::register_target(
  const Id& id, const std::string& string)
{
  impl_->register_target(id, string);
}

void craft::ClusterIoService::deregister_target(
  const Id& id, const std::string& string)
{
  impl_->deregister_target(id, string);
}

void craft::ClusterIoService::listen(const Address& address)
{
  impl_->listen(address);
}

void craft::ClusterIoService::close()
{
  impl_->close();
}

craft::IoService::cluster_connect_result
craft::ClusterIoService::cluster_connect(const Id& id, const Address& address)
{
  LOG_DEBUG_F("io_service")
    << "cluster_connect target " << id << " address " << address;

  if (address.empty()) {
    // Todo: better validation
    return cluster_connect_result::invalid_address;
  }

  // The node's own entry may appear as either the bound listen address or the
  // advertised address; both take the local-peer fast path rather than opening
  // a real connection to ourselves (which would fail under NAT without hairpin).
  if (address == impl_->listen_address() ||
      (impl_->advertised_address() &&
       address == *impl_->advertised_address())) {
    impl_->post_connect();
    return cluster_connect_result::success;
  }

  if (impl_->find_connection(address)) {
    LOG_DEBUG_F("io_service") << "already connected to " << address;
    return cluster_connect_result::already_connected;
  }

  impl_->handlers().for_each_connection_handler(
    [&address](const auto& handler) {
      std::ostringstream os;
      os << "Connecting: " << address;
      handler->on_event(os.str());
    });

  auto connection = impl_->pending_connection(address);
  if (connection) {
    connection->async_connect(address, bind_address_);
  }
  return cluster_connect_result::success;
}

void craft::ClusterIoService::cluster_disconnect()
{
  LOG_DEBUG_F("io_service") << "cluster disconnect";
  impl_->close_all_connections();
  LOG_DEBUG_F("io_service") << "Remaining connections";
  impl_->for_each_connection(
    [](auto& connection) { LOG_DEBUG_F("io_service") << &connection; });
}

struct craft::ClusterIoService::connection_handle
  : public craft::IoService::connection_handle,
  public AsyncStreamSocket,
  public std::enable_shared_from_this<connection_handle> {

  ClusterIoServiceImpl& io_service_;
  /* Observers are notified of a disconnect only after a notified connect
   * or accept. */
  bool connected_notified_;
  connection_handle(ClusterIoService& io_service)
    : AsyncStreamSocket { io_service.impl_->io_service() }
    , io_service_ { *io_service.impl_ }
    , connected_notified_ { false }
  {
  }

  connection_handle(TcpConnection& connection)
    : AsyncStreamSocket { connection.io_service_.io_service() }
    , io_service_ { connection.io_service_ }
    , connected_notified_ { connection.connected_notified_ }
  {
    /* assign() throws if the connection has already been released or
     * closed. That only happens via TcpConnection::close(), which clears
     * pending_/connections_ before releasing the stream, so a throw here
     * never leaves the connection dangling in either registry. The
     * exception is caught and logged by the REST dispatch caller
     * (UriParser::parse_and_enqueue() in wire_protocol.cpp). */
    AsyncStreamSocket::assign(connection.release());
  }

  void async_read(Streambuf& buf,
    IoService::connection_handle::completion_handler_type completion_handler,
    IoService::connection_handle::handler_type read_handler) override
  {
    AsyncStreamSocket::async_read(
      buf, std::move(completion_handler), std::move(read_handler));
  }

  void async_read_until(Streambuf& buf, char delim,
    IoService::connection_handle::handler_type read_handler) override
  {
    AsyncStreamSocket::async_read_until(buf, delim, std::move(read_handler));
  }

  void async_write(const ConstBuffer& buf,
    IoService::connection_handle::handler_type write_handler) override
  {
    AsyncStreamSocket::async_write(
      buf, std::move(write_handler));
  }

  void cancel() override { AsyncStreamSocket::cancel(); }

  std::shared_ptr<AsyncStreamSocket> get_shared() override {
    return shared_from_this();
  }

  /* A handle can be destroyed without ever having been assigned a stream:
   * async_connect() hands the caller a handle together with the error when
   * the stream factory fails to connect. release() tolerates that, and the
   * remaining teardown is guarded so that nothing escapes the destructor -
   * an escaping exception terminates the process. */
  ~connection_handle() override
  {
    /* The try block must be inside the destructor body: a function-try-block
     * would rethrow the caught exception on reaching the end of the handler,
     * terminating the process instead of guarding against it. */
    try {
      if (auto stream = release()) {
        stream->shutdown();
        if (connected_notified_) {
          io_service_.notify_observers(
            [stream_ptr = stream.get()](
              auto obs) { obs->notify_disconnected(stream_ptr); });
        }
      }
    } catch (const std::exception& e) {
      log_warn() << "Failed to shut down connection handle: " << e.what();
    } catch (...) {
      log_warn() << "Failed to shut down connection handle: unknown exception";
    }
  }
};

std::shared_ptr<craft::IoService::connection_handle>
craft::ClusterIoService::make_connection_handle(
  ClusterIoServiceImpl&, TcpConnection& connection)
{
  return std::make_shared<connection_handle>(connection);
}

void craft::ClusterIoService::async_connect(const Address& address,
  async_connect_completion_handler_type completion_handler)
{
  auto handle = std::make_shared<connection_handle>(*this);

  // Use TCP factory for Unix domain sockets, TLS factory for network sockets.
  // A network bind address is meaningless for a Unix socket connection.
  const bool is_unix_socket = address.type() == Address::Type::unix_socket;
  const std::optional<Address> connect_bind_address =
    is_unix_socket ? std::optional<Address>{} : bind_address_;
  std::unique_ptr<ClusterIoStream> stream;
  if (is_unix_socket) {
    stream = impl_->tcp_factory_.connect(address, connect_bind_address);
  } else {
    stream = impl_->stream_factory_.connect(address, connect_bind_address);
  }

  if (!stream) {
    /* The factory already logged the reason for the failure. The handle is
     * passed on without a stream, so it must survive destruction without one
     * (see ~connection_handle()). */
    completion_handler(make_system_error_code(ECONNREFUSED), handle);
    return;
  }

  auto connect_completion_handler
    = [this, handle, completion_handler](const auto& ec) {
        if (ec) {
          completion_handler(ec, handle);
          return;
        }
        const std::string local_address = handle->local_address()
          ? handle->local_address()->to_string()
          : "unknown";
        const std::string remote_address = handle->remote_address()
          ? handle->remote_address()->to_string()
          : "unknown";
        const char* scheme = handle->scheme();
        handle->connected_notified_ = true;
        impl_->notify_observers(
          [handle, &local_address, &remote_address, scheme](auto obs) {
            obs->notify_connected(
              { handle->stream_ptr(), local_address, remote_address, scheme });
          });
      };

  auto handshake_completion_handler
    = [handle, completion_handler](const auto& ec) {
        completion_handler(ec, handle);
      };

  handle->assign(std::move(stream));
  handle->wait_connected(
    connect_completion_handler, handshake_completion_handler);
}

void craft::ClusterIoService::async_resolve(const std::string& address,
  unsigned short port, async_resolve_handler_type handler)
{
  auto resolver
    = std::make_unique<boost::asio::ip::tcp::resolver>(impl_->io_service());
  // We're moving out the resolver object in the same statement, use the
  // pointer directly.
  auto* resolver_ptr = resolver.get();
  resolver_ptr->async_resolve(address, std::to_string(port),
    [resolver = std::move(resolver), handler = std::move(handler)](
      const auto& ec, boost::asio::ip::tcp::resolver::results_type entries) {
      std::vector<Address> addrs;
      if (!ec) {
        addrs.reserve(entries.size());
        for (const auto& entry : entries) {
          addrs.emplace_back(
            entry.endpoint().address(), entry.endpoint().port());
        }
      }
      handler(ec, std::move(addrs));
    });
}

void craft::ClusterIoService::register_rest(
  const std::string& path, rest_handler_type handler)
{
  LOG_DEBUG_F("cluster_io_service") << "Register rest endpoint " << path;
  impl_->register_rest(path, handler);
}

void craft::ClusterIoService::deregister_rest(const std::string& path)
{
  impl_->deregister_rest(path);
}

void craft::ClusterIoService::close(const Id& id)
{
  std::shared_ptr<TcpConnection> connection = impl_->find_connection(id);
  if (connection != nullptr) {
    connection->remove_from_connections();
  } else {
    log_debug("ClusterIoService")
      << "close: connection for " << id << "not found";
  }
}

void craft::ClusterIoService::send(
  const std::shared_ptr<const Rpc>& rpc, const Id& id)
{
  impl_->send(rpc, id);
}

void craft::ClusterIoService::broadcast(const std::shared_ptr<const Rpc>& rpc,
  const craft::IoService::broadcast_group& targets)
{
  SegmentRouter& router= impl_->get_segment_router();

  // If segment_id is empty use direct broadcast to all
  if (router.get_segment_id().is_nil()) {
    impl_->broadcast(rpc, targets);
  } else {
    try {
      SegmentRouter::RoutingPlan route= router.compute_routing(targets);
      broadcast_group local;
      std::for_each(route.local_targets.begin(), route.local_targets.end(),
        [&local](auto i) { local.insert(i); });
      impl_->broadcast(rpc, local);
      for(const auto& representative : route.representatives)
      {
        // representative.first is the remote segment id,
        // representative.second is the representative for
        // that segment. Build a relay target set
        // containing every node in that segment (representative +
        // relay_targets) and ship a single RelayedBroadcast envelope
        // to the representative. The representative unwraps and
        // delivers the original rpc locally.
        broadcast_group relay;
        auto relay_targets = route.relay_targets.find(representative.first);
        if (relay_targets != route.relay_targets.end()) {
          for (const auto& i : relay_targets->second) {
            relay.insert(i);
          }
        }
        LOG_DEBUG_F("cluster_io_service")
          << " relayed broadcast to " << representative.second
          << " for " << relay.size() << " targets";
        impl_->send_relayed_broadcast(rpc, representative.second, relay);
      }
      broadcast_group fallback;
      std::for_each(route.fallback_targets.begin(), route.fallback_targets.end(),
        [&fallback](auto i) {
          fallback.insert(i);
      });
      impl_->broadcast(rpc, fallback);
    } catch (const std::exception& e) {
      LOG_DEBUG_F("cluster_io_service") << " caught exception in broadcast: " << e.what();
    }
  }
}

void craft::ClusterIoService::broadcast_to_target_type(
  const std::shared_ptr<const Rpc>& rpc, const std::string& target_type)
{
  impl_->broadcast_to_target_type(rpc, target_type);
}

bool craft::ClusterIoService::post(
  std::function<void(const craft::error_code&)> fn)
{
  return impl_->post(std::move(fn));
}

std::shared_ptr<craft::IoService::deadline_timer>
craft::ClusterIoService::make_deadline_timer(const char* name)
{
  return impl_->make_deadline_timer(name);
}

const craft::ClockSource& craft::ClusterIoService::clock_source() const
{
  return clock_;
}

craft::Address craft::ClusterIoService::listen_address() const
{
  return impl_->listen_address();
}

std::vector<craft::Address> craft::ClusterIoService::listen_addresses() const
{
  return impl_->listen_addresses();
}

size_t craft::ClusterIoService::acceptor_count() const
{
  return impl_->acceptor_count();
}

std::string craft::ClusterIoService::statistics() const
{
  return std::string();
}

size_t craft::ClusterIoService::run_one()
{
  impl_->io_service().restart();
  return impl_->io_service().run_one();
}

size_t craft::ClusterIoService::run()
{
  impl_->io_service().restart();
  return impl_->io_service().run();
}

void craft::ClusterIoService::stop()
{
  impl_->io_service().stop();
  impl_->cancel_all();
}

bool craft::ClusterIoService::stopped() const
{
  return impl_->io_service().stopped();
}

craft::ClusterIoService::io_service_native_type&
craft::ClusterIoService::native_handle()
{
  return impl_->io_service();
}

std::optional<std::string> craft::ClusterIoService::get_cluster_name() const
{
  return impl_->get_cluster_name();
}

void craft::ClusterIoService::set_cluster_name(const std::string& name)
{
  impl_->set_cluster_name(name);
}

void craft::ClusterIoService::set_advertised_address(
  std::optional<Address> address)
{
  impl_->set_advertised_address(std::move(address));
}

void craft::ClusterIoService::set_connection_policy(
  std::unique_ptr<IoServiceConnectionPolicy> policy)
{
  impl_->set_connection_policy(std::move(policy));
}

void craft::ClusterIoService::set_node_isolation(NodeIsolation mode) {
  LOG_DEBUG_F("cluster_io_service")
    << "Setting node isolation to " << static_cast<int>(mode);
  switch (mode) {
  case NodeIsolation::none:
    impl_->set_isolated(false);
    break;
  case NodeIsolation::connectivity:
    impl_->set_isolated(true);
    impl_->close_all_connections();
    break;
  }
}

craft::Ptree craft::ClusterIoService::as_ptree() const
{
  if (impl_) {
    return impl_->as_ptree();
  }

  Ptree ret;
  ret.put("not_instantiated", "");
  return ret;
}

void craft::ClusterIoService::register_status_observer(StatusObserver* observer)
{
  impl_->register_status_observer(observer);
}

void craft::ClusterIoService::deregister_status_observer(
  StatusObserver* observer)
{
  impl_->deregister_status_observer(observer);
}

void craft::ClusterIoService::notify_status_observers(
  const std::function<void(StatusObserver*)>& fn)
{
  impl_->notify_observers(fn);
}

void craft::ClusterIoService::dump_segment_routing(std::ostream& os) const
{
  impl_->get_segment_router().dump(os);
}

std::ostream& craft::operator<<(std::ostream& os, const craft::SegmentId& sid)
{
  return os << sid.as_id();
}

void craft::ClusterIoService::relayed_broadcast(
    const MessageFrame::Type& type,
    const std::shared_ptr<const Buffer>& buf,
    const IoService::broadcast_group& relay_targets)
{
  impl_->relayed_broadcast(type, buf, relay_targets);
}
