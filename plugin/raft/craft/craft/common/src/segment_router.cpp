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

#include "craft/segment_router.hpp"

#include <algorithm>
#include <ostream>
#include <set>

std::ostream& craft::operator<<(std::ostream& os, const craft::PeerInfo& peer_info)
{
  return (
    os << "id: " << peer_info.peer_id
    << " segment_id: " << peer_info.segment_id
    << " service_type: " << peer_info.service_type
    << " ref_count: " << peer_info.ref_count);
}

craft::SegmentRouter::SegmentRouter(const craft::SegmentId local_segment_id)
  : local_segment_id_(local_segment_id)
{
  LOG_DEBUG_F("segment_router") << "segment_router constructor local_segment: " << local_segment_id;
}

craft::SegmentRouter::~SegmentRouter()
{
  LOG_DEBUG_F("segment_router") << "segment_router destructor local_segment: " << local_segment_id_;
}

void craft::SegmentRouter::update_peer(const craft::Id& peer_id,
                                       const craft::SegmentId& segment_id,
                                       const std::string& service_type)
{
  LOG_DEBUG_F("segment_router") << peer_id << " segment_id : " << segment_id
                               << " service type : " << service_type
                               << " local_segment " << local_segment_id_;

  /* Currently the broadcast happens only for messages which are consumed
     by the server. The broadcast can go client -> server or server -> server.
     Therefore, we ignore peers that are not server type. */
  if (service_type != "server")
    return;

  try {
    /* Currently single threaded execution in the ClusterIoService event loop */
    auto peer = peers_.find(peer_id);
    if (peer != peers_.end()) {
      PeerInfo& pi = std::get<1>(*peer);
      // Found peer, segment coud change
      LOG_DEBUG_F("segment_router")
        << " orig_peer: " << pi
        << "\n new_peer: " << peer_id << " seg: " << segment_id
        << " service: " << service_type;
      craft::SegmentId old_segment = pi.segment_id;
      pi.segment_id= segment_id;
      pi.ref_count++;
      assert(pi.service_type == service_type);

      if (pi.segment_id != old_segment) {
        /* Peer has changed it segment_id */
        auto selected = representatives_.find(old_segment);
        if (selected != representatives_.end() &&
            (*selected).second == pi.peer_id) {
          // Representative segment_id has been changed
          representatives_.erase(selected);
          select_representative(old_segment);
        }
        select_representative(segment_id);
      }
    } else {
      // Peer not found add it
      PeerInfo peer_info;
      peer_info.peer_id= peer_id;
      peer_info.segment_id= segment_id;
      peer_info.service_type= service_type;
      peer_info.ref_count= 1;
      peers_.insert(std::pair<craft::Id, PeerInfo>(peer_id, peer_info));
      select_representative(segment_id);
    }
  } catch(const std::exception& e) {
    LOG_DEBUG_F("segment_router")
      << peer_id << " " << segment_id << " caught exception: " << e.what();
  }
}

void craft::SegmentRouter::remove_peer(const craft::Id& peer_id,
                                       const std::string& service_type)
{
  LOG_DEBUG_F("segment_router")
    << peer_id << " local_segment " << local_segment_id_;

  /* Peers with other than server type service are not stored */
  if (service_type != "server")
    return;

  auto peer = peers_.find(peer_id);
  if (peer != peers_.end()) {
    try {
      PeerInfo& peer_info= std::get<1>(*peer);
      craft::SegmentId segment_id = peer_info.segment_id;
      /** there may be several connections which can route
        messages to this peer, remove peer only after all
        connections are removed. */
      assert(peer_info.ref_count > 0);
      peer_info.ref_count--;
      if (peer_info.ref_count == 0) {
        peers_.erase(peer);
        auto r = representatives_.find(segment_id);
        if (r != representatives_.end() &&
            r->second == peer_id) {
          // Representative has been removed from segment
          representatives_.erase(r);
          // Select a new representative for this segment
          select_representative(segment_id);
        }
      }
    } catch(const std::exception& e) {
      LOG_DEBUG_F("segment_router")
        << peer_id << " caught exception: " << e.what();
    }
  } else {
    LOG_DEBUG_F("segment_router") << " peer not found " << peer_id;
  }
}

craft::SegmentRouter::RoutingPlan
craft::SegmentRouter::compute_routing(const IoService::broadcast_group& targets) const
{
  RoutingPlan route;
  std::set<craft::Id> target_ids;
  std::map<craft::SegmentId, craft::Id> pending_representative_targets;
  for (const auto& target : targets) {
    target_ids.insert(target);
  }
  LOG_DEBUG_F("segment_router") << " local_segment " << local_segment_id_;
  for(const auto& target : targets) {
    LOG_DEBUG_F("segment_router") << " target : " << target;
    const craft::Id& target_id = target;
    auto peer= peers_.find(target_id);

    if (peer == peers_.end()) {
      // Not registered in router (unkown id) --> fallback_targets
      route.fallback_targets.push_back(target_id);
      continue;
    }

    const PeerInfo& peer_info= (*peer).second;
    LOG_DEBUG_F("segment_router")
      << " peer segment id " << peer_info.segment_id;

    if (peer_info.segment_id == local_segment_id_) {
      // Known peer, segment maches local --> local_targets
      route.local_targets.push_back(target_id);
    } else if (peer_info.segment_id.is_nil()) {
      // Known peer, peer's segment is nill --> fallback_targets
      route.fallback_targets.push_back(target_id);
    } else {
      const craft::SegmentId& seg = peer_info.segment_id;
      std::optional<craft::Id> representative = get_representative(seg);

      if (!representative) {
        // Known peer, remote segment with no rep available --> fallback_targets
        route.fallback_targets.push_back(target_id);
        continue;
      }

      if (target_id == *representative) {
        pending_representative_targets.emplace(seg, *representative);
        continue;
      }

      const bool representative_in_group = (target_ids.find(*representative) != target_ids.end());

      auto relay_it = route.relay_targets.find(seg);
      if (relay_it == route.relay_targets.end()) {
        route.representatives.insert(std::pair<craft::SegmentId, craft::Id>(seg, *representative));
        relay_it = route.relay_targets.emplace(seg, std::vector<craft::Id>{}).first;
      }

      pending_representative_targets.erase(seg);

      auto& relay_bucket = relay_it->second;
      relay_bucket.push_back(target_id);

      if (representative_in_group) {
        auto rep_pos = std::find(relay_bucket.begin(), relay_bucket.end(), *representative);
        if (rep_pos == relay_bucket.end()) {
          relay_bucket.insert(relay_bucket.begin(), *representative);
        } else if (rep_pos != relay_bucket.begin()) {
          relay_bucket.erase(rep_pos);
          relay_bucket.insert(relay_bucket.begin(), *representative);
        }
      }
    }
  }

  for (const auto& entry : pending_representative_targets) {
    const craft::SegmentId& seg = entry.first;
    const craft::Id& rep_id = entry.second;
    auto relay_it = route.relay_targets.find(seg);
    if (relay_it != route.relay_targets.end()) {
      const auto& relay_bucket = relay_it->second;
      if (std::find(relay_bucket.begin(), relay_bucket.end(), rep_id) != relay_bucket.end()) {
        continue;
      }
    }
    route.fallback_targets.push_back(rep_id);
  }

  return route;
}

std::optional<craft::Id> craft::SegmentRouter::get_representative(const craft::SegmentId& segment_id) const
{
  LOG_DEBUG_F("segment_router")
    << " segment : " << segment_id << " local_segment :" << local_segment_id_;

  if (segment_id.is_nil() || segment_id == local_segment_id_)
    return std::nullopt; // no representative if segment is nill or same as local segment

  auto representative= representatives_.find(segment_id);
  if (representative != representatives_.end()) {
    const craft::Id& id = std::get<1>(*representative);
    LOG_DEBUG_F("segment_router") << id;
    return id;
  }
  return std::nullopt;
}

const craft::PeerInfo* craft::SegmentRouter::get_peer_info(const craft::Id& peer_id) const
{
  LOG_DEBUG_F("segment_router")
    << " peer_info : " << peer_id << " local_segment :" << local_segment_id_;
  const craft::PeerInfo* peer = nullptr;
  auto peer_it= peers_.find(peer_id);
  if (peer_it != peers_.end()) {
    peer= &((*peer_it).second);
  }
  return peer;
}

void craft::SegmentRouter::dump(std::ostream& os) const
{
  os << "SegmentRouter local_segment=" << local_segment_id_ << "\n";
  os << "  peers (" << peers_.size() << "):\n";
  for (const auto& entry : peers_) {
    os << "    " << entry.second << "\n";
  }
  os << "  representatives (" << representatives_.size() << "):\n";
  for (const auto& entry : representatives_) {
    os << "    " << entry.first << " -> " << entry.second << "\n";
  }
  os << "  relayed_targets_dropped_local_segment= "
     << relayed_targets_dropped_local_segment_ << "\n";
  os << "  relayed_targets_dropped_no_connection= "
     << relayed_targets_dropped_no_connection_ << "\n";
}

craft::Ptree craft::SegmentRouter::as_ptree() const
{
  Ptree state;
  state.put("local_segment", local_segment_id_.to_string());

  Ptree peers;
  for (const auto& entry : peers_) {
    const PeerInfo& pi = entry.second;
    Ptree peer;
    peer.put("id", pi.peer_id.to_string());
    peer.put("segment_id", pi.segment_id.to_string());
    peer.put("service_type", pi.service_type);
    peer.put("ref_count", pi.ref_count);
    peers.push_back(std::make_pair("", peer));
  }
  state.add_child("peers", peers);

  Ptree reps;
  for (const auto& entry : representatives_) {
    Ptree rep;
    rep.put("segment_id", entry.first.to_string());
    rep.put("peer_id", entry.second.to_string());
    reps.push_back(std::make_pair("", rep));
  }
  state.add_child("representatives", reps);

  state.put("relayed_targets_dropped_local_segment",
    relayed_targets_dropped_local_segment_);
  state.put("relayed_targets_dropped_no_connection",
    relayed_targets_dropped_no_connection_);

  return state;
}

void craft::SegmentRouter::select_representative(const craft::SegmentId& segment_id)
{
  LOG_DEBUG_F("segment_router") << " segment_id : " << segment_id
                                << " local_segment :" << local_segment_id_;

  if (segment_id == local_segment_id_ )
    return; // no representative for local segment

  if (segment_id.is_nil())
    return; // no representative if segmentation is not used

  auto selected = representatives_.find(segment_id);
  if (selected != representatives_.end())
    return; // representative already selected

  auto r_it = peers_.begin();
  while (r_it != peers_.end()) {
    const PeerInfo& peer_info= std::get<1>(*r_it);
    if (peer_info.segment_id == segment_id) {
      // Found suitable represesentative
      representatives_.insert(std::pair<craft::SegmentId, craft::Id>(
                                segment_id, peer_info.peer_id));
      break;
    }
    r_it++;
  }

  if (r_it == peers_.end()) {
    LOG_DEBUG_F("segment_router") << " segment_id : " << segment_id
                                  << " local_segment :" << local_segment_id_;
  }
}

void craft::SegmentRouter::increment_dropped_local_segment()
{
  relayed_targets_dropped_local_segment_++;
}

void craft::SegmentRouter::increment_dropped_no_connection()
{
  relayed_targets_dropped_no_connection_++;
}
