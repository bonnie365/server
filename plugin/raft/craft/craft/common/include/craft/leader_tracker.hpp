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

#pragma once
#ifndef CRAFT_LEADER_TRACKER_HPP
#define CRAFT_LEADER_TRACKER_HPP

#include "craft/deadline_timer_state.hpp"
#include "craft/io_service.hpp"
#include "craft/io_service_handler.hpp"
#include "leader_info.hpp"
#include "rpc_visitor.hpp"

#include <set>
#include <vector>

namespace craft {
class LeaderTrackerHandler {
public:
  virtual ~LeaderTrackerHandler() = default;
  virtual void on_leader_change() = 0;
};

//
// Leader tracker tries to keep information about current leader
// as up to date as possible. It handlers io service on_connect()
// and on_disconnect() calls keeping service list up to date.
//
// Current leader can also be updated from RPC leader hint when
// it takes precedence over tracker guess.
//
// Leader tracker maintains interal timer which can be reset
// or cancelled by request. If timer times out, new leader will
// be guessed on round robin fashion.
//
class LeaderTracker : public IoServiceHandler,
                      public RpcVisitor,
                      public std::enable_shared_from_this<LeaderTracker> {
public:
  class connection_handler : public IoServiceConnectionHandler {
  public:
    connection_handler(LeaderTracker& leader_tracker)
      : leader_tracker_(leader_tracker)
    {
    }
    void on_event(const std::string&) override { }
    void on_connect(const ServiceList& services) override
    {
      leader_tracker_.on_connect(services);
    }
    void on_disconnect(const ServiceList& services) override
    {
      leader_tracker_.on_disconnect(services);
    }

  private:
    LeaderTracker& leader_tracker_;
  };
  /**
   * @param io_service Reference to IO service
   * @param op_context Free form string for operating context
   * @param handler Reference to owner handler implementation.
   */
  LeaderTracker(
    IoService& io_service, const Id& id, const std::string& op_context);
  ~LeaderTracker() override;

  /** Update cluster addresses where leader tracker will try to connect */
  void update_cluster_addresses(const std::vector<Address>& addresses);

  /** Stop tracking for good: clears the cluster address list (so the
   * periodic reconnect timer stops re-arming, same as
   * update_cluster_addresses({})) and also tells visit() to stop opening
   * a fresh connection for a LeaderRequestResult that is already in
   * flight -- nothing is left to ever close such a connection once the
   * owner has called this. Unlike update_cluster_addresses({}), which a
   * caller may legitimately pass for a transient "no addresses right
   * now" state while still actively tracking, this is a one-way,
   * explicit "I am done with this tracker" signal. */
  void stop_tracking();

  /** Register active @p handler. The handler gets notified on leader change
   * until it gets deregistered if it has reset the timer by using
   * reset_timer().
   */
  void register_handler(LeaderTrackerHandler* handler);
  /** Register passive @p handler. The handler gets notified on leader
   * changes until it gets deregistered.
   */
  void register_passive_handler(LeaderTrackerHandler* handler);
  /** Deregister @p handler.  */
  void deregister_handler(LeaderTrackerHandler* handler);
  // Update service list on connect
  void on_connect(const ServiceList& service_list);

  // Update service list on disconnect
  void on_disconnect(const ServiceList& service_list);

  // Leader request result handling
  using RpcVisitor::visit;
  void visit(const std::shared_ptr<const LeaderRequestResult>&) override;
  void on_recv(const std::shared_ptr<const Rpc>& rpc) { rpc->accept(*this); }

  // Update current leader from hint
  void current_leader_hint(const LeaderInfo& current_leader);

  // Return currently known leader
  const LeaderInfo& current_leader() const { return current_leader_; }

  /**
   * Return a broadcast group for Leader offloading.
   * The @p proximate_server is used to determine if the broadcast
   * should be used. If the closest server is the same as the leader,
   * unicast will be preferred and broadcast group is returned as empty.
   *
   * @return Broadcast group.
   */
  IoService::broadcast_group broadcast_group(const Id& proximate_server) const;

  // Reset leader tracker timer
  void reset_timer(const LeaderTrackerHandler*);

  // Cancel leader tracker timer
  void cancel_timer(const LeaderTrackerHandler*);

  Clock::duration leader_timeout() const { return timeout_; }

private:
  LeaderTracker(const LeaderTracker&) = delete;
  LeaderTracker& operator=(const LeaderTracker&) = delete;
  void broadcast_leader_request_call();
  void notify_handlers() const;
  void notify_passive_handlers() const;
  /* Cluster addresses is the authoritative list of addresses
   * to maintain connectivity with. It should be initially updated
   * based on cluster address seed list, and after that maintained
   * based on CcEvent server list */
  std::vector<Address> cluster_addresses_;
  /* Set only by stop_tracking(). Deliberately separate from
   * cluster_addresses_.empty(): a tracker that never calls
   * update_cluster_addresses() at all (mraft::Server's own tracker,
   * which connects once per --cluster-address itself and relies on
   * visit() below to reach a leader learned from a LeaderRequestResult)
   * also has an always-empty cluster_addresses_, for an unrelated
   * reason, and must not be mistaken for "stopped". */
  bool tracking_stopped_{false};
  const std::string op_context_;
  std::shared_ptr<IoServiceConnectionHandler> connection_handler_;
  std::set<LeaderTrackerHandler*> handlers_;
  std::set<LeaderTrackerHandler*> passive_handlers_;
  /* The list of servers the connection has been established with. */
  ServiceList servers_;
  /** Currently known leader. If the leader tracker timer expires, this
   * field is reset.
   */
  LeaderInfo current_leader_;
  /** Last known leader. This field is reset only when updating the
   * current_leader_.
   */
  LeaderInfo last_known_leader_;
  // Highest seen term used to filter outdated leader request results.
  std::set<const LeaderTrackerHandler*> active_handlers_;
  std::shared_ptr<DeadlineTimerState> timer_state_;
  /* Periodic timer that re-issues cluster_connect() against every entry in
   * cluster_addresses_. Runs whenever cluster_addresses_ is non-empty so
   * that follower-to-follower (non-leader) links are re-established after
   * transient disconnects. cluster_connect() is a no-op for live or
   * in-flight connections, so the periodic firing is cheap. */
  std::shared_ptr<DeadlineTimerState> reconnect_timer_state_;
  void schedule_reconnect();
  Clock::duration timeout_;
  RpcSeqno last_rpc_seqno_;
  struct stats {
    size_t timers_expired { 0 };
  } stats_;
};

typedef std::shared_ptr<LeaderTracker> leader_tracker_ptr;
} // namespace craft

#endif // CRAFT_LEADER_TRACKER_HPP
