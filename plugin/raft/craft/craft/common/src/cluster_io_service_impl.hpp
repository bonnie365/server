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
#ifndef CRAFT_ASIO_IO_SERVICE_IMPL_HPP
#define CRAFT_ASIO_IO_SERVICE_IMPL_HPP

#include "craft/clock_source.hpp"
#include "craft/cluster_io_service.hpp"
#include "craft/io_service_connection_policy.hpp"
#include "craft/latency_tracker.hpp"
#include "craft/ptree.hpp"
#include "craft/variant_socket.hpp"
#include "craft/tcp_stream.hpp"
#include "deadline_timer.hpp"
#include "handler_maps.hpp"
#include "io_tracker.hpp"
#include "tcp_connection.hpp"
#include "craft/segment_router.hpp"

#include "rpc_dispatch.hpp"

#include <boost/asio/version.hpp>
#include "boost/container/small_vector.hpp"

#include <random>
#include <vector>

namespace craft {
#if BOOST_ASIO_VERSION < 101200
using io_service_type = boost::asio::io_service;
#else
using io_service_type = boost::asio::io_context;
#endif // BOOST_ASIO_VERSION < 101200
static inline std::string host_name(const std::string& address)
{
  size_t pos(address.find(":"));
  if (pos == std::string::npos) {
    std::ostringstream os;
    os << "invalid address: '" << address << "'";
    throw RuntimeError(os.str());
  }
  return address.substr(0, address.find(":"));
}

static inline std::string service_name(const std::string& address)
{
  size_t pos(address.find(":"));
  if (pos == std::string::npos) {
    std::ostringstream os;
    os << "invalid address '" << address << "'";
    throw RuntimeError(os.str());
  }
  return address.substr(pos + 1);
}

class ClusterIoServiceImpl {
public:
  using accept_filter_type = std::function<bool(const Address&)>;

  ClusterIoServiceImpl(ClusterIoStreamFactory& stream_factory,
    const RpcReader& reader, const ClusterIoServiceParams& params,
    accept_filter_type accept_filter, const std::string& component = "")
    : stats()
    , mutex_()
    , io_tracker_()
    , io_service_()
    , stream_factory_(stream_factory)
    , tcp_factory_()
    , acceptors_()
    , accept_filter_(std::move(accept_filter))
    , handlers_()
    , pending_accepted_()
    , accepted_()
    , pending_connections_()
    , connections_()
    , connection_timeout_(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::duration<double>(params.connection_timeout)))
    , status_timer_()
    , tasks_()
    , rpc_reader_(reader)
    , local_rpc_queue_()
    , targets_()
    , rest_()
    , rpc_dispatch_(io_tracker_)
    , component_(component.size() ? component + "::io_service" : "io_service")
    , status_observers_ {}
    , isolated_ { false }
    , cluster_name_(params.cluster_name)
    , segment_router_(params.segment_id)
  {
    status_timer_ = make_deadline_timer("status");
  }

  ~ClusterIoServiceImpl();

  // Non-copyable
  ClusterIoServiceImpl(const ClusterIoServiceImpl&) = delete;
  ClusterIoServiceImpl& operator=(const ClusterIoServiceImpl&) = delete;

  io_service_type& io_service() { return io_service_; }

  std::shared_ptr<TcpConnection> find_connection(const Id& id);
  std::shared_ptr<TcpConnection> find_connection(const Address& address);
  void broadcast(const std::shared_ptr<const Rpc>& rpc,
                 const IoService::broadcast_group& targets);
  void broadcast_to_target_type(
    const std::shared_ptr<const Rpc>& rpc, const std::string& target_type);
  void relayed_broadcast(const craft::MessageFrame::Type type,
                         const std::shared_ptr<const Buffer>& buf,
                         const IoService::broadcast_group& relay_targets);
  /** Wrap rpc in a RelayedBroadcast envelope addressed to targets and
   *  send it to the representative. The representative, on receipt,
   *  delivers the original rpc to each target that lives in its local
   *  segment (including itself). */
  void send_relayed_broadcast(const std::shared_ptr<const craft::Rpc>& rpc,
                              const Id& representative,
                              const IoService::broadcast_group& targets);
  void send(const std::shared_ptr<const Rpc>& rpc, const Id& id);
  /** True if id is registered as a local target on this node. */
  bool has_local_target(const Id& id) const;
  void close_all_connections();
  void for_each_connection(const std::function<void(TcpConnection&)>& fn)
  {
    std::for_each(pending_connections_.begin(), pending_connections_.end(),
      [&fn](const auto& value) { fn(*value.second); });
    std::for_each(connections_.begin(), connections_.end(),
      [&fn](const auto& value) { fn(*value.second); });
    std::for_each(accepted_.begin(), accepted_.end(),
      [&fn](const auto& value) { fn(*value.second); });
    std::for_each(pending_accepted_.begin(), pending_accepted_.end(),
      [&fn](const auto& value) { fn(*value.second); });
  }
  std::shared_ptr<IoService::deadline_timer> make_deadline_timer(
    const char* name);

  // Support for multiple acceptors
  struct AcceptorInfo {
    std::unique_ptr<ClusterIoStreamAcceptor> stream_acceptor;
    VariantAcceptor acceptor;
    Address listen_address;

    AcceptorInfo(io_service_type& io_service, Address addr)
      : acceptor(io_service), listen_address(std::move(addr)) {}
  };

  void accept_handler(std::shared_ptr<TcpConnection> connection,
    AcceptorInfo* acceptor_info = nullptr);

  void listen(const Address& address);
  void close();
  Address listen_address() const;
  std::vector<Address> listen_addresses() const;
  size_t acceptor_count() const;

  void register_handler(const std::shared_ptr<IoServiceConnectionHandler>&);
  void unregister_handler(const std::shared_ptr<IoServiceConnectionHandler>&);

  void register_handler(
    const Id& id, Rpc::type_id type, IoServiceHandler::rpc_handler_func fn);
  void deregister_handler(const Id& id, Rpc::type_id type);
  void register_target(const Id&, const std::string&);
  void deregister_target(const Id&, const std::string&);
  void register_rest(
    const std::string& path, IoService::rest_handler_type handler);
  void deregister_rest(const std::string& path);

  ServiceList services() const;

  std::shared_ptr<TcpConnection> pending_connection(
    const Address& remote_address);

  /**
   * Resolution returned by resolve_duplicate to TcpConnection.
   *
   *   admit: the caller proceeds with inserting new_services into
   *     connections_/accepted_ normally. displaced is empty.
   *
   *   ! admit: the caller does not insert new_services and closes
   *     the new TCP. displaced is empty.
   *
   *   admit + non-empty displaced: the caller inserts new_services
   *     as in the admit case, and afterwards close()s every
   *     connection in displaced. The displaced connections live on
   *     the opposite-direction map; closing them after the insert
   *     means their notify_removed finds the new connection as a
   *     sibling and suppresses on_disconnect for the services it
   *     re-provides.
   */
  struct DuplicateResolution {
    bool admit;
    boost::container::small_vector<std::shared_ptr<TcpConnection>, 4>
      displaced;
  };

  /**
   * Resolve duplicate connections when new_services is about to be
   * advertised on a connection that lives in the map identified by
   * incoming_is_outbound (true: connections_, false: accepted_).
   *
   * The method inspects the opposite-direction map, gathers any
   * connections whose services overlap (by id) with new_services,
   * and forwards (new_services, union of those connections'
   * services, incoming_is_outbound) to the installed policy. The
   * verdict is translated into a DuplicateResolution; this method
   * does not itself mutate connections_ or accepted_.
   *
   * If no policy is installed, or there are no overlaps, the
   * result is {admit=true, displaced={}}.
   *
   * Preconditions:
   *   - Called from within the io_service thread, so connections_
   *     and accepted_ may be inspected without taking mutex_.
   *   - Called before the new connection has been inserted into
   *     its map.
   */
  DuplicateResolution resolve_duplicate(
    const ServiceList& new_services, bool incoming_is_outbound) const;

  void set_connection_policy(std::unique_ptr<IoServiceConnectionPolicy> policy)
  {
    connection_policy_ = std::move(policy);
  }

  void register_local_peer();

  /* Notify that the TcpConnection was removed from connections. */
  void notify_removed(const TcpConnection* connection);

  class connect_post_completion_handler {
  public:
    connect_post_completion_handler(ClusterIoServiceImpl& impl)
      : impl_(impl)
    {
    }
    void operator()() { impl_.register_local_peer(); }

  private:
    ClusterIoServiceImpl& impl_;
  };

  void post_connect()
  {
    boost::asio::post(io_service_, connect_post_completion_handler(*this));
  }

  bool post_local(const Id&, const std::shared_ptr<const Rpc>&);

  class local_task_completion_handler {
  public:
    local_task_completion_handler(ClusterIoServiceImpl& impl)
      : impl_(impl)
    {
    }
    void operator()()
    {
      const auto now = ClockSource::now();
      while (true) {
        std::unique_lock<std::mutex> lock(impl_.mutex_);
        if (impl_.tasks_.empty())
          break;
        auto task(std::move(impl_.tasks_.front()));
        impl_.tasks_.pop_front();
        lock.unlock();
        impl_.post_latency_stats_.record(now - task.queued_at, now);
        task.fn(craft::error_code());
      }
    }

  private:
    ClusterIoServiceImpl& impl_;
  };
  bool post(std::function<void(const craft::error_code&)>);
  void cancel_all();
  void status_timer_handler();

  craft::handler_maps& handlers() { return handlers_; }

  struct stats {
    size_t bytes_sent { 0 };
    size_t bytes_received { 0 };
  } stats;
  Ptree as_ptree() const;
  void record_history(const std::shared_ptr<const Rpc>&);
  void register_status_observer(ClusterIoService::StatusObserver*);
  void deregister_status_observer(ClusterIoService::StatusObserver*);
  template <class F> void notify_observers(const F& func)
  {
    std::for_each(status_observers_.begin(), status_observers_.end(),
      [&func](auto observer) { func(observer); });
  }
  io_service_type& native() { return io_service_; }
  void set_isolated(bool val);
  const std::optional<std::string>& get_cluster_name() const
  {
    return cluster_name_;
  }

  void set_cluster_name(std::optional<std::string> cluster_name)
  {
    cluster_name_ = std::move(cluster_name);
  }

  /* Address advertised in service registrations; unset -> the bound listen
     address. */
  void set_advertised_address(std::optional<Address> address)
  {
    advertised_address_ = std::move(address);
  }
  const std::optional<Address>& advertised_address() const
  {
    return advertised_address_;
  }
  SegmentRouter& get_segment_router() { return segment_router_; }

private:
  void start_accept();
  void start_accept(AcceptorInfo& acceptor_info);
  void do_accept();
  void do_accept(AcceptorInfo& acceptor_info);
  std::shared_ptr<TcpConnection> find_best_connection(
    const Id& target_id, craft::Rpc::type_id rpc_type);
  friend class ClusterIoService;
  std::mutex mutex_;
  // Note that io_tracker_ lifetime must be longer than io_service_.
  // This is because io_tracker_ is used by TcpConnection objects.
  IoTracker io_tracker_;
  io_service_type io_service_;
  ClusterIoStreamFactory& stream_factory_;
  TcpStreamFactory tcp_factory_;

  std::vector<std::unique_ptr<AcceptorInfo>> acceptors_;
  /* Accepted connections filter. */
  accept_filter_type accept_filter_;
  craft::handler_maps handlers_;
  /* Connections which have been accepted, but haven't yet
     completed initial handshake to exchange service endpoints. */
  TcpConnection::PendingMap pending_accepted_;
  TcpConnection::EstablishedMap accepted_;
  /* Connections which have been initiated or established, but haven't yet
     completed initial handshake to exchange service endpoints. */
  TcpConnection::PendingMap pending_connections_;
  /* Connections which were initiated by this instance and have completed
     handshake. These connections are preferred when sending messages. */
  TcpConnection::EstablishedMap connections_;
  Clock::Duration connection_timeout_;
  std::shared_ptr<IoService::deadline_timer> status_timer_;
  struct QueuedTask {
    std::function<void(const craft::error_code&)> fn;
    Clock::time_point queued_at;
  };
  std::deque<QueuedTask> tasks_;
  mutable LatencyTracker post_latency_stats_;
  // RPC dispatching
  friend class TcpConnection;
  const RpcReader& rpc_reader_;
  boost::container::small_vector<std::shared_ptr<const Rpc>, 16> local_rpc_queue_;
  std::set<std::pair<Id, std::string>> targets_;
  std::map<std::string, IoService::rest_handler_type> rest_;
  RpcDispatch rpc_dispatch_;
  std::string component_;
  std::vector<ClusterIoService::StatusObserver*> status_observers_;
  bool isolated_;
  std::optional<std::string> cluster_name_;
  std::optional<Address> advertised_address_;
  SegmentRouter segment_router_;
  std::unique_ptr<IoServiceConnectionPolicy> connection_policy_;
};

// TODO: Move into tcp_stream.cpp unit
static inline boost::asio::ip::tcp protocol_from_system_type(int domain)
{
  if (domain == AF_INET) {
    return boost::asio::ip::tcp::v4(); // IPv4 protocol
  } else if (domain == AF_INET6) {
    return boost::asio::ip::tcp::v6(); // IPv6 protocol
  } else {
    throw std::runtime_error("Unsupported protocol type");
  }
}

} // namespace craft

#endif // CRAFT_ASIO_IO_SERVICE_IMPL_HPP
