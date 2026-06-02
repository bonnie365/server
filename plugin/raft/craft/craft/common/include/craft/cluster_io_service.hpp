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

#ifndef CRAFT_ASIO_IO_SERVICE_HPP
#define CRAFT_ASIO_IO_SERVICE_HPP

#include "io_service.hpp"
#include "segment_id.hpp"

#include "ptree.hpp"
#include "system_clock_source.hpp"

#include <boost/asio/version.hpp>

#include <optional>
#include <vector>

// Forward declaration for getting native handle
namespace boost {
namespace asio {
#if BOOST_ASIO_VERSION < 101200
  class io_service;
#else
  class io_context;
#endif // BOOST_ASIO_VERSION < 101200
} // namespace asio
} // namespace boost

namespace craft {

class ClusterIoServiceImpl;
class ClusterIoStreamFactory;
class TcpConnection;

class not_connected : public std::runtime_error {
public:
  not_connected()
    : std::runtime_error("not connected")
  {
  }
};

/** Parameters to ClusterIoService */
struct ClusterIoServiceParams {
  /** Connection timeout for cluster connections. Cluster connections
   * will be closed if there is no read activity within this period.
   * Keepalive messages are sent in periods of connection_timeout/3.
   * Zero denotes that connection timeouts are disabled. Default is
   * three seconds, meaning that keepalives are sent every second.
   */
  double connection_timeout{3.0};

  /** Default bind address to be set for outgoing connections.
   * If not provided, the first suitable address passed to
   * `ClusterIoService::listen()` call will be automatically picked.
   */
  std::optional<Address> bind_address{std::nullopt};

  /** When set, only nodes with matching cluster names can establish
   * connections.
   */
  std::optional<std::string> cluster_name{std::nullopt};

  /** segmentID that identifies its datacenter. By default
      empty value indicates no segmentation.
   */
  SegmentId segment_id{};
};

class ClusterIoService : public IoService {
public:
#if BOOST_ASIO_VERSION < 101200
  using io_service_native_type = boost::asio::io_service;
#else
  using io_service_native_type = boost::asio::io_context;
#endif // BOOST_ASIO_VERSION < 101200

  using address_filter_type = std::function<bool(const Address&)>;
  static address_filter_type allow_filter;

  ClusterIoService(ClusterIoStreamFactory&, const RpcReader& reader,
    const ClusterIoServiceParams& params,
    address_filter_type address_filter = allow_filter,
    const std::string& component = "");
  ~ClusterIoService() override;

  /* IoService interface */
  void register_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&) override;
  void unregister_handler(
    const std::shared_ptr<IoServiceConnectionHandler>&) override;

  void register_handler(
    const Id&, Rpc::type_id, IoServiceHandler::rpc_handler_func) override;
  void deregister_handler(const Id&, Rpc::type_id) override;

  void register_target(const Id&, const std::string&) override;
  void deregister_target(const Id&, const std::string&) override;

  void listen(const Address&) override;
  void close() override;
  cluster_connect_result cluster_connect(const Id&, const Address&) override;
  void cluster_disconnect() override;
  struct resolver_handle;
  struct connection_handle;
  /* Helper to make connection handle out of TcpConnection
   * object. This steals the socket object from tcp_connection. */
  static std::shared_ptr<IoService::connection_handle> make_connection_handle(
    ClusterIoServiceImpl&, TcpConnection&);

  void async_connect(const Address& address,
    async_connect_completion_handler_type completion_handler) override;
  void async_resolve(const std::string& address, unsigned short port,
    async_resolve_handler_type handler) override;
  void register_rest(const std::string&, rest_handler_type) override;
  void deregister_rest(const std::string&) override;

  void close(const Id&) override;

  void send(const std::shared_ptr<const Rpc>& rpc, const Id& id) override;
  void broadcast(const std::shared_ptr<const Rpc>& rpc,
    const IoService::broadcast_group& targets) override;
  void relayed_broadcast(const craft::MessageFrame::Type& type,
    const std::shared_ptr<const Buffer>& buf,
    const IoService::broadcast_group& relay_targets) override;
  void broadcast_to_target_type(
    const std::shared_ptr<const Rpc>& rpc, const std::string& target_type)
    override;
  bool post(std::function<void(const craft::error_code&)>) override;

  std::shared_ptr<deadline_timer> make_deadline_timer(
    const char* name) override;
  const ClockSource& clock_source() const override;

  Address listen_address() const override;
  std::vector<Address> listen_addresses() const;
  size_t acceptor_count() const;
  std::string statistics() const override;

  size_t run_one() override;
  size_t run() override;
  void stop() override;
  bool stopped() const override;

  io_service_native_type& native_handle();

  Ptree as_ptree() const;

  void register_status_observer(StatusObserver* observer) override;
  void deregister_status_observer(StatusObserver* observer) override;
  void notify_status_observers(
    const std::function<void(StatusObserver*)>&) override;

  /** Dump the segment routing state (local segment id, known peers,
   *  representatives) to os. Must be called from the io thread
   *  (e.g. via post()) as it reads segment router state without
   *  locking.
   */
  void dump_segment_routing(std::ostream& os) const;

  /* Node isolation instrumentation. */
  enum class NodeIsolation {
    /** No isolation. */
    none,
    /** All established connections are closed and no further connections
     * are allowed. */
    connectivity
  };


  /** Return the cluster name. */
  std::optional<std::string> get_cluster_name() const override;

  /** Update the cluster name after construction. */
  void set_cluster_name(const std::string& name);

  /** Set the address advertised in service registrations (nullopt -> the bound
   *  listen address). */
  void set_advertised_address(std::optional<Address> address);

  /** Set node isolation mode. */
  void set_node_isolation(NodeIsolation);

  /** Install (or, with nullptr, uninstall) a connection policy. */
  void set_connection_policy(
    std::unique_ptr<IoServiceConnectionPolicy> policy) override;

private:
  ClusterIoService(const ClusterIoService&) = delete;
  ClusterIoService& operator=(const ClusterIoService&) = delete;

  std::optional<Address> bind_address_;
  std::string component_;
  ClusterIoServiceImpl* impl_;
  SystemClockSource clock_;
};
} // namespace craft

#endif // CRAFT_ASIO_IO_SERVICE_HPP
