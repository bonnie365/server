/*
 * Copyright (C) 2026 MariaDB plc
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
#ifndef CRAFT_SEGMENT_ROUTER_HPP
#define CRAFT_SEGMENT_ROUTER_HPP

#include "craft/id.hpp"
#include "craft/io_service.hpp"
#include "craft/ptree.hpp"
#include "craft/segment_id.hpp"
#include <iosfwd>
#include <map>
#include <optional>

namespace craft {

struct PeerInfo {
  craft::Id peer_id;
  craft::SegmentId segment_id;
  std::string service_type;
  int ref_count;
};

class SegmentRouter {
public:
  explicit SegmentRouter(const craft::SegmentId local_segment_id);

  ~SegmentRouter();
  /** Update topology from keepalive data */
  void update_peer(const craft::Id& peer_id, const craft::SegmentId& segment_id,
                   const std::string& service_type);
  void remove_peer(const craft::Id& peer_id, const std::string& service_type);

  /** Compute routing plan for broadcast */
  struct RoutingPlan {
    /** Targets in local segment - send directly */
    std::vector<craft::Id> local_targets;
    /** Representatives for remote segments */
    std::map<craft::SegmentId, craft::Id> representatives;
    /** Targets to relay through each representative */
    std::map<craft::SegmentId, std::vector<craft::Id>> relay_targets;
    /** Targets with no representative - send directly */
    std::vector<craft::Id> fallback_targets;
  };

  /* Compute routing plan for broadcast targets */
  RoutingPlan compute_routing(
    const IoService::broadcast_group& targets) const;

  /** Get current representative for a segment */
  std::optional<craft::Id> get_representative(const craft::SegmentId& segment_id) const;

  /** Get local segment id */
  craft::SegmentId get_segment_id() const { return local_segment_id_; }

  /** Get peer info based on peer id */
  const craft::PeerInfo* get_peer_info(const craft::Id& peer_id) const;

  /** Dump routing state (local segment, peers, representatives) to os.
   *  Must be called on the owning ClusterIoService io thread; reads
   *  router state without locking. */
  void dump(std::ostream& os) const;

  /** Routing state as a property tree: local segment, peer table,
   *  elected representatives, and drop counters. Must be called on
   *  the owning ClusterIoService io thread; reads router state
   *  without locking. */
  Ptree as_ptree() const;

  /* Increment disagnostic counters. */
  void increment_dropped_local_segment();
  void increment_dropped_no_connection();

private:
  craft::SegmentId local_segment_id_;

  // peer_id --> PeerInfo : Currently known peers
  std::map<craft::Id, PeerInfo> peers_;

  // segment_id --> peer_id : Current representatives per segment
  std::map<craft::SegmentId, craft::Id> representatives_;

  /** Select representative for segment */
  void select_representative(const craft::SegmentId& segment_id);

  // Diagnostic counters (exposed via dump() and GET_STATUS).
  uint64_t relayed_targets_dropped_local_segment_{0};
  uint64_t relayed_targets_dropped_no_connection_{0};
};

std::ostream& operator<<(std::ostream& os, const craft::PeerInfo&);
} // namespace craft

#endif // CRAFT_SEGMENT_ROUTER_HPP
