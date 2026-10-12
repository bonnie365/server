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

#include "craft/leader_tracker.hpp"
#include "craft/leader_tracker_rpc.hpp"
#include "craft/logger.hpp"
#include "craft/exception.hpp"

#include <algorithm>

craft::LeaderTracker::LeaderTracker(
  IoService& io_service, const Id& id, const std::string& op_context)
  : IoServiceHandler(io_service, id, "leader-tracker")
  , cluster_addresses_()
  , op_context_(op_context)
  , connection_handler_(std::make_shared<connection_handler>(*this))
  , handlers_()
  , passive_handlers_()
  , servers_()
  , current_leader_()
  , last_known_leader_()
  , active_handlers_()
  , timer_state_(
      std::make_shared<DeadlineTimerState>(io_service_, "leader-tracker"))
  , reconnect_timer_state_(std::make_shared<DeadlineTimerState>(
      io_service_, "leader-tracker-reconnect"))
  , timeout_(std::chrono::milliseconds(500))
  , last_rpc_seqno_()
  , stats_()
{
  io_service_.register_handler(connection_handler_);
  auto fn
    = [this](const std::shared_ptr<const Rpc>& rpc) { rpc->accept(*this); };
  io_service_.register_handler(self(), craft::Rpc::leader_request_result, fn);
  io_service_.register_target(self(), "leader-tracker");
}

craft::LeaderTracker::~LeaderTracker()
{
  io_service_.deregister_target(self(), "leader-tracker");
  io_service_.deregister_handler(self(), craft::Rpc::leader_request_result);
  io_service_.unregister_handler(connection_handler_);
  timer_state_->cleanup();
  reconnect_timer_state_->cleanup();
}

void craft::LeaderTracker::update_cluster_addresses(const std::vector<Address>& addresses)
{
  cluster_addresses_ = addresses;
  for (auto& address : addresses) {
    io_service_.cluster_connect(Id(), address);
  }
  schedule_reconnect();
}

void craft::LeaderTracker::stop_tracking()
{
  tracking_stopped_ = true;
  update_cluster_addresses({});
}

void craft::LeaderTracker::schedule_reconnect()
{
  if (cluster_addresses_.empty() || reconnect_timer_state_->is_active()) {
    return;
  }
  reconnect_timer_state_->expires_from_now(timeout_, [this]() {
    for (const auto& address : cluster_addresses_) {
      io_service_.cluster_connect(Id(), address);
    }
    schedule_reconnect();
  });
}

void craft::LeaderTracker::register_handler(LeaderTrackerHandler* handler)
{
  if (! handlers_.insert(handler).second) {
    throw RuntimeError("leader tracker handler already registered");
  }
}

void craft::LeaderTracker::register_passive_handler(LeaderTrackerHandler* handler)
{
  if (!passive_handlers_.insert(handler).second) {
    CRAFT_THROW_ERROR(
      RuntimeError, "passive leader tracker handler already registered");
  }
}

void craft::LeaderTracker::deregister_handler(LeaderTrackerHandler* handler)
{
  if (handlers_.erase(handler) != 1 &&
      passive_handlers_.erase(handler) != 1) {
    CRAFT_THROW_ERROR(RuntimeError, "leader tracker handler not registered");
  }
}

void craft::LeaderTracker::on_connect(const ServiceList& services)
{
  HANDLER_LOG_DEBUG_F(*this, "leader_tracker") << "on connect: " << services;
  bool servers_changed { false };
  std::for_each(
    services.cbegin(), services.cend(), [this, &servers_changed](auto service) {
      if (service.type() == "server") {
        HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
          << "server: " << service.id();
        servers_changed |= servers_.insert(service).second;
      }
    });

  if (current_leader_.id() == Id::nil() && ! servers_.empty()
    && servers_changed) {
    reset_timer(nullptr);
    broadcast_leader_request_call();
  }
}

static bool cluster_addresses_contains(
  const std::vector<craft::Address>& cluster_addresses,
  const craft::Address& addr)
{
  return std::count_if(cluster_addresses.begin(), cluster_addresses.end(),
           [&addr](const craft::Address& val) { return val == addr; })
    > 0;
}

void craft::LeaderTracker::on_disconnect(const ServiceList& service_list)
{
  /* Remove servers which are not in the submitted cluster addresses.
   * Keep the ones in cluster addresses to avoid loosing track of
   * servers which have been partitioned. */
  for (const auto& i : service_list) {
    if (i.type() == "server"
      && !cluster_addresses_contains(cluster_addresses_, i.address())) {
      HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
        << "erase server on disconnect: " << i.id();
      servers_.erase(i);
    }
  }

  if (servers_.empty()) {
    craft::log_info() << "Leader tracker: No known servers left";
    return;
  }

  // Current leader was removed from servers list, try another one
  Service current { current_leader_.id(), "server", Address {}, false, SegmentId {} };
  if (servers_.find(current) == servers_.end()) {
    current_leader_ = LeaderInfo(servers_.begin()->id(),
      servers_.begin()->address(), current_leader_.term());
    HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
      << "notify handlers on disconnect";
    // Do not notify passive handlers as the new leader is not yet known.
    // Active handlers probe for the new leader.
    notify_handlers();
  }
}

void craft::LeaderTracker::visit(
  const std::shared_ptr<const LeaderRequestResult>& lrr)
{
  HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
    << "visit: " << *lrr;
  if (lrr->current_leader().term() < current_leader_.term()) {
    return;
  }

  auto prev_leader { current_leader_ };
  current_leader_ = lrr->current_leader();
  Service leader_server { current_leader_.id(), "server",
    current_leader_.address(), false , SegmentId {}};
  // Reconnect unless stop_tracking() has been called: a connection opened
  // past that point is never closed by anything, and keeps the owning
  // io_service's run() from ever going idle, so a result already in
  // flight when tracking stopped must not start one. A tracker that
  // never calls stop_tracking() -- mraft::Server's own tracker, or one
  // mid-reconfiguration with update_cluster_addresses({}) for a
  // transient "no addresses right now" -- relies on this reconnect to
  // reach a leader it only ever learns about from a LeaderRequestResult.
  if (!tracking_stopped_
      && servers_.find(leader_server) == servers_.end()) {
    io_service_.cluster_connect(
      current_leader_.id(), current_leader_.address());
  }

  HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
    << "notify handlers on leader update " << prev_leader << " -> "
    << current_leader_;
  // Dedup against last_known_leader_: it is written only at the end of
  // visit(), so it holds the leader from the previous LRR and is not
  // perturbed by on_disconnect() shuffling current_leader_ between LRRs.
  if (last_known_leader_.id() == current_leader_.id()
      && last_known_leader_.term() == current_leader_.term()) {
    // Re-discovery of the same leader; skip the log line.
  } else {
    craft::log_info() << "Current leader: id: " << current_leader_.id().to_string()
               << " term: " << current_leader_.term()
               << " address: " << current_leader_.address().to_string();
  }
  // Handlers must fire on every LRR: Client/Admin restart their RPC
  // pipeline here to retransmit stuck RPCs after transient disconnects,
  // regardless of whether the leader identity changed.
  notify_handlers();
  notify_passive_handlers();
  last_known_leader_ = current_leader_;
}

void craft::LeaderTracker::reset_timer(const LeaderTrackerHandler* handler)
{
  if (handler)
    active_handlers_.insert(handler);

  if (timer_state_->is_active()) {
    timer_state_->reset(timeout_);
    // Track this separately, it is very verbose under load.
    HANDLER_LOG_DEBUG_F(*this, "leader_tracker_timer_reset") << "reset";
  } else {
    timer_state_->expires_from_now(timeout_, [this]() {
      HANDLER_LOG_DEBUG_F(*this, "leader_tracker_timer") << "timer expired";
      ++stats_.timers_expired;
      if (!cluster_addresses_.empty()) {
        for (const auto& address : cluster_addresses_) {
          io_service_.cluster_connect(Id(), address);
        }
      }
      // Keep current_leader_ across timer expiries; on_disconnect()
      // clears it when the leader's session truly goes away, and
      // visit(LRR) replaces it when a higher-term election happens.
      // Re-probing here is enough -- no bail-out is needed.
      broadcast_leader_request_call();
      reset_timer(nullptr);
    });

    HANDLER_LOG_DEBUG_F(*this, "leader_tracker_timer")
      << "Leader tracker start timer expires from now: "
      << timer_state_->is_active() << " "
      << std::chrono::duration_cast<std::chrono::milliseconds>(
           timer_state_->expires_at() - io_service_.clock_source().cur_time())
           .count();
  }
}

void craft::LeaderTracker::cancel_timer(const LeaderTrackerHandler* handler)
{
  if (handler)
    active_handlers_.erase(handler);
  if (active_handlers_.empty() && timer_state_->is_active()) {
    HANDLER_LOG_DEBUG_F(*this, "leader_tracker_timer")
      << "Leader tracker cancel timer";
    timer_state_->cancel();
  }
}

void craft::LeaderTracker::current_leader_hint(const LeaderInfo& current_leader)
{
  if (current_leader.id().is_nil()
    || current_leader.term() <= current_leader_.term()) {
    return;
  }
  HANDLER_LOG_DEBUG_F(*this, "leader_tracker")
    << "updating current leader from hint: " << current_leader;
  current_leader_ = current_leader;
  notify_handlers();
  notify_passive_handlers();
}

craft::IoService::broadcast_group craft::LeaderTracker::broadcast_group(
  const Id& proximate_server) const
{
  if (proximate_server == current_leader_.id()) {
    return {};
  }
  IoService::broadcast_group ret;
  for (const auto& server : servers_) {
    ret.insert(server.id());
  }
  return ret;
}

void craft::LeaderTracker::broadcast_leader_request_call()
{
  craft::IoService::broadcast_group broadcast_group;
  std::for_each(servers_.cbegin(), servers_.cend(),
    [&broadcast_group](auto server) { broadcast_group.insert(server.id()); });

  if (broadcast_group.empty()) {
    if (!last_known_leader_.address().empty()) {
      craft::log_info() << "Reconnecting to last known leader "
        << last_known_leader_.id() << " " << last_known_leader_.address();
      io_service_.cluster_connect(
        last_known_leader_.id(), last_known_leader_.address());
    }
    return;
  }

  auto lrc { std::make_shared<LeaderRequestCall>(
    self(), RpcId(self(), ++last_rpc_seqno_)) };
  io_service_.broadcast(lrc, broadcast_group);
}

void craft::LeaderTracker::notify_handlers() const
{
  std::for_each(handlers_.cbegin(), handlers_.cend(), [this](auto handler) {
    if (active_handlers_.find(handler) != active_handlers_.end())
      handler->on_leader_change();
  });
}

void craft::LeaderTracker::notify_passive_handlers() const
{
  std::for_each(passive_handlers_.cbegin(), passive_handlers_.cend(), [](auto handler) {
    handler->on_leader_change();
  });
}
