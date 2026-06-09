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

#include "craft/id.hpp"
#include "craft/io_service.hpp"
#include "craft/segment_router.hpp"
#include "craft/io_service.hpp"
#include <boost/test/unit_test.hpp>

#include <map>

namespace {

// Verify that every target in the broadcast group appears exactly once
// across local_targets, relay_targets and fallback_targets of the
// routing plan. Representatives recorded in route.representatives are
// not counted: targets in the broadcast group that happen to be the
// representative for their segment must still be reachable through one
// of the three target buckets above.
void verify_routing_plan(
  const craft::IoService::broadcast_group& targets,
  const craft::SegmentRouter::RoutingPlan& route)
{
  std::map<craft::Id, int> counts;
  for (const auto& t : route.local_targets) {
    counts[t]++;
  }
  for (const auto& seg : route.relay_targets) {
    for (const auto& t : seg.second) {
      counts[t]++;
    }
  }
  for (const auto& t : route.fallback_targets) {
    counts[t]++;
  }
  for (const auto& target : targets) {
    auto it = counts.find(target);
    BOOST_REQUIRE_MESSAGE(it != counts.end(),
      "Target " << target
      << " not found in routing plan (local/relay/fallback)");
    BOOST_REQUIRE_MESSAGE(it->second == 1,
      "Target " << target << " appears " << it->second
      << " times in routing plan (expected exactly 1)");
  }
}

} // namespace

BOOST_AUTO_TEST_CASE(no_segmentation)
{
  craft::SegmentRouter router(craft::SegmentId {});
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId {}, "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId {}, "server");

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));

  // Segmentation is not used, no representatives and route contains
  // only local targets
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId {});
  BOOST_REQUIRE(!res);
  BOOST_REQUIRE(router.get_segment_id().is_nil());
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

BOOST_AUTO_TEST_CASE(one_segment)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId {});
  BOOST_REQUIRE(!res);
  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

BOOST_AUTO_TEST_CASE(two_segments)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server5"));

  // We have two segments, there should be representative for remote
  // and it should be first remote server
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server3"));

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 1);
  auto r= route.representatives.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(r != route.representatives.end());
  craft::SegmentId segment= std::get<0>(*r);
  craft::Id target= std::get<1>(*r);
  BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
  BOOST_REQUIRE(target == craft::Id("server3"));
  // We have only one remote segment
  BOOST_REQUIRE(route.relay_targets.size() == 1);
  for(auto rt : route.relay_targets)
  {
    craft::SegmentId segment= std::get<0>(rt);
    std::vector<craft::Id>& targets= std::get<1>(rt);
    BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
    BOOST_REQUIRE(targets.size() == 3);
    for (const auto& target : targets)
    {
      BOOST_REQUIRE(target == craft::Id("server3") ||
                    target == craft::Id("server4") ||
                    target == craft::Id("server5"));
    }
  }
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

BOOST_AUTO_TEST_CASE(two_segments_fallback)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId {}, "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server5"));
  group.insert(craft::Id("server6"));

  // We have two segments, there should be representative for remote
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server3"));

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 1);
  auto r= route.representatives.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(r != route.representatives.end());
  craft::SegmentId segment= std::get<0>(*r);
  craft::Id target= std::get<1>(*r);
  BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
  BOOST_REQUIRE(target == craft::Id("server3"));
  BOOST_REQUIRE(route.relay_targets.size() == 1);
  for(auto rt : route.relay_targets)
  {
    craft::SegmentId segment= std::get<0>(rt);
    auto targets= std::get<1>(rt);
    BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
    BOOST_REQUIRE(targets.size() == 3);
    for (const auto& target : targets)
    {
      BOOST_REQUIRE(target == craft::Id("server3") ||
                    target == craft::Id("server4") ||
                    target == craft::Id("server5"));
    }
  }
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
  for(auto fallback : route.fallback_targets)
  {
    BOOST_REQUIRE(fallback == craft::Id("server6"));
  }
}

BOOST_AUTO_TEST_CASE(two_segments_remove)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId ("west_us"), "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server6"));

  // Remove one of the local and remote servers (not representative)
  router.remove_peer(craft::Id("server5"), "server");
  router.remove_peer(craft::Id("server2"), "server");

  // We have two segments, there should be representative for remote
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server3"));

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 1);
  BOOST_REQUIRE(route.representatives.size() == 1);
  auto r= route.representatives.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(r != route.representatives.end());
  craft::SegmentId segment= std::get<0>(*r);
  craft::Id target= std::get<1>(*r);
  BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
  BOOST_REQUIRE(target == craft::Id("server3"));
  BOOST_REQUIRE(route.relay_targets.size() == 1);
  for(auto rt : route.relay_targets)
  {
    craft::SegmentId segment= std::get<0>(rt);
    auto targets= std::get<1>(rt);
    BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
    BOOST_REQUIRE(targets.size() == 3);
    for (const auto& target : targets)
    {
      BOOST_REQUIRE(target == craft::Id("server3") ||
                    target == craft::Id("server4") ||
                    target == craft::Id("server6"));
    }
  }
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
  BOOST_REQUIRE(route.fallback_targets[0] == craft::Id("server2"));
}

BOOST_AUTO_TEST_CASE(two_segments_remove_representative)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId ("west_us"), "server");

  // We have two segments, there should be representative for remote
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server3"));

  // Remove representative
  router.remove_peer(craft::Id("server3"), "server");

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server5"));
  group.insert(craft::Id("server6"));

  // Now we should have a new representative
  res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server4"));

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 1);
  BOOST_REQUIRE(route.relay_targets.size() == 1);
  for(auto rt : route.relay_targets)
  {
    craft::SegmentId segment= std::get<0>(rt);
    auto targets= std::get<1>(rt);
    BOOST_REQUIRE(segment == craft::SegmentId("west_us"));
    BOOST_REQUIRE(targets.size() == 3);
    for (const auto& target : targets)
    {
      BOOST_REQUIRE(target == craft::Id("server4") ||
                    target == craft::Id("server5") ||
                    target == craft::Id("server6"));
    }
  }
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

BOOST_AUTO_TEST_CASE(two_segments_no_representative)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId{}, "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId{}, "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId{}, "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId{}, "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server5"));
  group.insert(craft::Id("server6"));

  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(!res);

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 4);
}

BOOST_AUTO_TEST_CASE(two_segments_remove_segment)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");

  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server3"));

  // Remove segment
  router.remove_peer(craft::Id("server3"), "server");
  router.remove_peer(craft::Id("server4"), "server");
  router.remove_peer(craft::Id("server5"), "server");
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

// Mixed configuration where part of cluster is using segmentation and
// part is not
//
BOOST_AUTO_TEST_CASE(mixed_configuration)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Send few keepalives, we have 3 segments and last one has no id
  router.update_peer(craft::Id("server1"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId ("east_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId ("west_us"), "server");
  router.update_peer(craft::Id("server7"), craft::SegmentId{}, "server");
  router.update_peer(craft::Id("server8"), craft::SegmentId{}, "server");
  router.update_peer(craft::Id("server9"), craft::SegmentId{}, "server");

  // We have two segments, there should be representative for remote
  std::optional<craft::Id> res = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(res);
  BOOST_REQUIRE(*res == craft::Id("server4"));
  // No representative for nil segment
  std::optional<craft::Id> res2 = router.get_representative(craft::SegmentId{});
  BOOST_REQUIRE(!res2);
  // No representative for local segment
  std::optional<craft::Id> res3 = router.get_representative(craft::SegmentId{"east_us"});
  BOOST_REQUIRE(!res3);

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));
  group.insert(craft::Id("server5"));
  group.insert(craft::Id("server6"));
  group.insert(craft::Id("server7"));
  group.insert(craft::Id("server8"));
  group.insert(craft::Id("server9"));

  BOOST_REQUIRE(router.get_segment_id() == craft::SegmentId("east_us"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 3);
  BOOST_REQUIRE(route.representatives.size() == 1);
  BOOST_REQUIRE(route.relay_targets.size() == 1);
  auto relays = route.relay_targets.begin();
  BOOST_REQUIRE(relays != route.relay_targets.end());
  const auto& relay_targets = std::get<1>(*relays);
  BOOST_REQUIRE(relay_targets.size() == 3);
  BOOST_REQUIRE(route.fallback_targets.size() == 3);
}

// Three remote segments in addition to the local one. Each remote
// segment must elect its own representative independently, and a
// single broadcast must produce three relay envelopes.
BOOST_AUTO_TEST_CASE(three_remote_segments)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server5"), craft::SegmentId("central_us"), "server");
  router.update_peer(craft::Id("server6"), craft::SegmentId("central_us"), "server");
  router.update_peer(craft::Id("server7"), craft::SegmentId("asia"), "server");
  router.update_peer(craft::Id("server8"), craft::SegmentId("asia"), "server");

  // One representative per remote segment.
  BOOST_REQUIRE(router.get_representative(craft::SegmentId("west_us")));
  BOOST_REQUIRE(router.get_representative(craft::SegmentId("central_us")));
  BOOST_REQUIRE(router.get_representative(craft::SegmentId("asia")));

  craft::IoService::broadcast_group group;
  for (int i = 1; i <= 8; ++i) {
    group.insert(craft::Id("server" + std::to_string(i)));
  }

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 3);
  BOOST_REQUIRE(route.relay_targets.size() == 3);
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

// Broadcast group contains every node in a remote segment EXCEPT the
// elected representative. The representative still has to receive the
// relay envelope (so it can fan out), but it must not appear in the
// final delivery list since the originator did not target it.
BOOST_AUTO_TEST_CASE(broadcast_excludes_representative)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId("west_us"), "server");

  // server2 is the rep for west_us (smallest id in segment).
  std::optional<craft::Id> rep
    = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("server2"));

  // Broadcast to local + the two non-rep west_us peers.
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server3"));
  group.insert(craft::Id("server4"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 1);
  BOOST_REQUIRE(route.representatives.size() == 1);
  // server2 must still be the rep used to relay the envelope.
  auto r = route.representatives.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(r != route.representatives.end());
  BOOST_REQUIRE(std::get<1>(*r) == craft::Id("server2"));
  // server3 and server4 are the only delivery targets in west_us.
  auto relay = route.relay_targets.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(relay != route.relay_targets.end());
  // server2 is not in broadcast group
  BOOST_REQUIRE(std::get<1>(*relay).size() == 2);
}

// Broadcast group is a strict subset of known peers, restricted to the
// local segment. No relay envelope should be produced even though
// remote peers are known to the router.
BOOST_AUTO_TEST_CASE(broadcast_subset_local_only)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server4"), craft::SegmentId("west_us"), "server");

  // Remote rep is selected as a side effect of update_peer above.
  BOOST_REQUIRE(router.get_representative(craft::SegmentId("west_us")));

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 2);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 0);
}

// Degenerate case: routing an empty broadcast group must produce an
// empty plan, regardless of how many peers are known.
BOOST_AUTO_TEST_CASE(empty_broadcast_group)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("server2"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server3"), craft::SegmentId("west_us"), "server");

  craft::IoService::broadcast_group group;
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.empty());
  BOOST_REQUIRE(route.representatives.empty());
  BOOST_REQUIRE(route.relay_targets.empty());
  BOOST_REQUIRE(route.fallback_targets.empty());
}

// Broadcast group contains an id that is not registered in the router
// (e.g. keepalive has not arrived yet, or the node was dropped from
// topology). Such targets must still be accounted for in the plan so
// the upper layer can attempt direct delivery.
BOOST_AUTO_TEST_CASE(unknown_peer_in_broadcast_group)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  // Helper enforces that server2 (unknown to the router) appears
  // exactly once in local/relay/fallback. fallback_targets is the
  // natural bucket since the router has no segment information.
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 1);
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
}

// Multiple connections may report the same peer. update_peer must
// accumulate the references and remove_peer must only drop the peer
// once every reference has been released.
BOOST_AUTO_TEST_CASE(peer_ref_count)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server1"), craft::SegmentId("west_us"), "server");

  const craft::PeerInfo* info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info != nullptr);
  BOOST_REQUIRE(info->ref_count == 2);

  // First remove drops only one reference; peer remains.
  router.remove_peer(craft::Id("server1"), "server");
  info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info != nullptr);
  BOOST_REQUIRE(info->ref_count == 1);

  // Second remove releases the last reference; peer is gone.
  router.remove_peer(craft::Id("server1"), "server");
  info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info == nullptr);
}

// The router only tracks server-role peers. update_peer with any other
// service type must be a no-op so that client-side connections do not
// pollute the routing topology.
BOOST_AUTO_TEST_CASE(non_server_peer_filtered)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("client1"), craft::SegmentId("east_us"), "client");

  BOOST_REQUIRE(router.get_peer_info(craft::Id("server1")) != nullptr);
  BOOST_REQUIRE(router.get_peer_info(craft::Id("client1")) == nullptr);

  // remove_peer for a non-server type must also be a no-op even if
  // the peer was never inserted.
  router.remove_peer(craft::Id("client1"), "client");
  BOOST_REQUIRE(router.get_peer_info(craft::Id("server1")) != nullptr);
}

// A broadcast may target a non-server peer (e.g. a client receiving a
// reply). Such peers are intentionally not stored in the router's
// topology, so they must still be accounted for in the routing plan
// for the upper layer to attempt direct delivery.
//
BOOST_AUTO_TEST_CASE(client_target_in_broadcast_group)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("client1"), craft::SegmentId("east_us"), "client");

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("client1"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  // client1 is unknown to the router (filtered by service type) and
  // must end up in fallback_targets so direct delivery is attempted.
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 1);
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
}

// The local node's own id is registered as a target on
// ClusterIoService but is not propagated through update_peer. A
// broadcast that includes self must still account for it — local
// delivery happens through post_local in the broadcast layer, so the
// router should classify the unknown self-id as a fallback target.
BOOST_AUTO_TEST_CASE(self_in_broadcast_group)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Only remote-reported peers are added; the local node ("server1")
  // never enters the router's topology.
  router.update_peer(craft::Id("server2"), craft::SegmentId("east_us"), "server");

  craft::IoService::broadcast_group group;
  group.insert(craft::Id("server1"));
  group.insert(craft::Id("server2"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  BOOST_REQUIRE(route.local_targets.size() == 1);
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
}

// Reconfiguration scenario: a peer is moved to a different segment.
// update_peer asserts on a segment change, so the legitimate protocol
// is to release the previous reference via remove_peer before
// announcing the new segment. Verifies that the router converges on
// the new segment id and re-elects representatives accordingly.
BOOST_AUTO_TEST_CASE(peer_changes_segment)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  router.update_peer(craft::Id("server1"), craft::SegmentId("west_us"), "server");

  std::optional<craft::Id> rep
    = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("server1"));

  // Drop the existing reference and re-announce server1 in a new
  // segment.
  router.remove_peer(craft::Id("server1"), "server");
  router.update_peer(craft::Id("server1"), craft::SegmentId("central_us"), "server");

  const craft::PeerInfo* info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info != nullptr);
  BOOST_REQUIRE(info->segment_id == craft::SegmentId("central_us"));

  // No west_us peers remain.
  BOOST_REQUIRE(!router.get_representative(craft::SegmentId("west_us")));
  // server1 is now the rep for central_us.
  rep = router.get_representative(craft::SegmentId("central_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("server1"));
}

// Race between connection teardown and reconnect: a remote peer is
// reported by two server-server connections, then it shuts down and
// reconnects with a different segment_id before all of the previous
// connections have been torn down. The new connection's keepalive
// arrives while the old PeerInfo entry is still alive (ref_count > 0).
// The router must converge on the new segment_id as soon as the new
// keepalive is processed; otherwise broadcasts during the teardown
// window are routed using stale topology.
BOOST_AUTO_TEST_CASE(reconnect_with_new_segment_before_old_connections_drained)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));

  // Two concurrent connections both report server1 in west_us.
  router.update_peer(craft::Id("server1"), craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("server1"), craft::SegmentId("west_us"), "server");

  const craft::PeerInfo* info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info != nullptr);
  BOOST_REQUIRE(info->ref_count == 2);
  BOOST_REQUIRE(info->segment_id == craft::SegmentId("west_us"));

  // One of the old connections begins teardown (ref drops to 1).
  router.remove_peer(craft::Id("server1"), "server");

  // server1 reconfigures and a new connection lands BEFORE the second
  // old connection has called remove_peer. Its keepalive announces
  // server1 in central_us.
  router.update_peer(craft::Id("server1"), craft::SegmentId("central_us"), "server");

  info = router.get_peer_info(craft::Id("server1"));
  BOOST_REQUIRE(info != nullptr);
  BOOST_REQUIRE(info->segment_id == craft::SegmentId("central_us"));
  BOOST_REQUIRE(!router.get_representative(craft::SegmentId("west_us")));
  std::optional<craft::Id> rep
    = router.get_representative(craft::SegmentId("central_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("server1"));
}

// Pinpoint regression test for the "first non-rep target dropped"
// failure mode in compute_routing. Five non-rep targets are broadcast
// at once with the representative excluded from the group; all five
// must appear in relay_targets, not four.
BOOST_AUTO_TEST_CASE(many_non_rep_targets_preserved)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // "rep_node" lex-sorts before "target*" so it is selected as rep.
  router.update_peer(craft::Id("rep_node"),
    craft::SegmentId("west_us"), "server");
  for (int i = 1; i <= 5; ++i) {
    router.update_peer(craft::Id("target" + std::to_string(i)),
      craft::SegmentId("west_us"), "server");
  }

  std::optional<craft::Id> rep
    = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("rep_node"));

  craft::IoService::broadcast_group group;
  for (int i = 1; i <= 5; ++i) {
    group.insert(craft::Id("target" + std::to_string(i)));
  }

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  auto relay = route.relay_targets.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(relay != route.relay_targets.end());
  BOOST_REQUIRE(std::get<1>(*relay).size() == 5);
}

// Regression test: the elected representative is not guaranteed to be
// the lex-smallest peer in its segment. select_representative early-
// returns when a representative is already chosen for the segment
// (segment_router.cpp), and the new-peer branch of update_peer does
// not displace it. So if a larger-Id peer is registered first and a
// smaller-Id peer joins later, the rep keeps the larger Id while
// std::set<Id> iteration (in compute_routing and the broadcast group)
// visits the smaller-Id peer first.
//
// In that arrangement, when both peers are in the broadcast group,
// compute_routing must still place the rep in exactly one bucket.
// With the current implementation the rep ends up in both
// relay_targets[seg] (via the representative_in_group branch when the
// smaller-Id peer is processed) and fallback_targets (via the post-
// loop drain of pending_representative_targets when the rep itself is
// processed last) — duplicate delivery, violating the routing-plan
// invariant.
BOOST_AUTO_TEST_CASE(rep_id_greater_than_segment_mate_in_group)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));

  // Register the larger-Id peer first; it becomes the representative.
  // Then register a smaller-Id peer in the same segment; it does NOT
  // displace the rep because select_representative bails out when a
  // rep is already set.
  router.update_peer(craft::Id("zzz_rep"),
    craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("aaa_peer"),
    craft::SegmentId("west_us"), "server");

  std::optional<craft::Id> rep
    = router.get_representative(craft::SegmentId("west_us"));
  BOOST_REQUIRE(rep);
  BOOST_REQUIRE(*rep == craft::Id("zzz_rep"));

  // Both peers in the broadcast group. memcmp ordering on the
  // string-constructed Ids visits aaa_peer before zzz_rep.
  craft::IoService::broadcast_group group;
  group.insert(craft::Id("aaa_peer"));
  group.insert(craft::Id("zzz_rep"));

  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);

  // Routing-plan invariant: every target in the group appears in
  // exactly one of local/relay/fallback. This is the assertion that
  // currently fails because zzz_rep ends up in two buckets.
  verify_routing_plan(group, route);

  // Per the design doc, since the rep is in the group AND another
  // peer in the rep's segment is also in the group, the rep must be
  // delivered through the relay envelope, not via fallback.
  auto relay = route.relay_targets.find(craft::SegmentId("west_us"));
  BOOST_REQUIRE(relay != route.relay_targets.end());
  BOOST_REQUIRE(relay->second.size() == 2);
  BOOST_REQUIRE(route.fallback_targets.empty());
}

// Broadcast group contains local targets and only one
// remote segment peer that is same as representative
BOOST_AUTO_TEST_CASE(only_representative)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // "rep_node" lex-sorts before "target*" so it is selected as rep.
  router.update_peer(craft::Id("rep_node"),
    craft::SegmentId("west_us"), "server");
  for (int i = 1; i <= 3; ++i) {
    router.update_peer(craft::Id("target" + std::to_string(i)),
      craft::SegmentId("east_us"), "server");
  }
  craft::IoService::broadcast_group group;
  for (int i = 1; i <= 3; ++i) {
    group.insert(craft::Id("target" + std::to_string(i)));
  }
  // Group contains only representative from west_us segment
  group.insert(craft::Id("rep_node"));
  craft::SegmentRouter::RoutingPlan route= router.compute_routing(group);
  verify_routing_plan(group, route);
  auto relay = route.relay_targets.find(craft::SegmentId("west_us"));
  // Repesentative should be in fallback targets
  BOOST_REQUIRE(relay == route.relay_targets.end());
  BOOST_REQUIRE(route.local_targets.size() == 3);
  BOOST_REQUIRE(route.representatives.size() == 0);
  BOOST_REQUIRE(route.relay_targets.size() == 0);
  BOOST_REQUIRE(route.fallback_targets.size() == 1);
  BOOST_REQUIRE(route.fallback_targets[0] == craft::Id("rep_node"));
}

// Verify SegmentRouter::as_ptree() reflects the same state as dump():
// local segment, every peer (with id/segment_id/service_type/ref_count),
// every elected representative, and both drop counters.
BOOST_AUTO_TEST_CASE(segment_router_as_ptree)
{
  craft::SegmentRouter router(craft::SegmentId("east_us"));
  // Two peers in remote segment west_us; first becomes rep.
  router.update_peer(craft::Id("west_a"),
    craft::SegmentId("west_us"), "server");
  router.update_peer(craft::Id("west_b"),
    craft::SegmentId("west_us"), "server");
  // Same peer announced twice from two connections to exercise ref_count.
  router.update_peer(craft::Id("east_b"),
    craft::SegmentId("east_us"), "server");
  router.update_peer(craft::Id("east_b"),
    craft::SegmentId("east_us"), "server");
  // Bump drop counters so the ptree carries non-zero values.
  router.increment_dropped_local_segment();
  router.increment_dropped_no_connection();
  router.increment_dropped_no_connection();

  craft::Ptree pt = router.as_ptree();

  BOOST_REQUIRE_EQUAL(pt.get<std::string>("local_segment"), "east_us");
  BOOST_REQUIRE_EQUAL(
    pt.get<uint64_t>("relayed_targets_dropped_local_segment"), 1u);
  BOOST_REQUIRE_EQUAL(
    pt.get<uint64_t>("relayed_targets_dropped_no_connection"), 2u);

  // Index peers by id so the test does not rely on iteration order.
  std::map<std::string, craft::Ptree> peers;
  for (const auto& entry : pt.get_child("peers")) {
    BOOST_REQUIRE(entry.first.empty());
    peers.emplace(entry.second.get<std::string>("id"), entry.second);
  }
  BOOST_REQUIRE_EQUAL(peers.size(), 3u);
  BOOST_REQUIRE_EQUAL(peers.at("west_a").get<std::string>("segment_id"),
    "west_us");
  BOOST_REQUIRE_EQUAL(peers.at("west_a").get<std::string>("service_type"),
    "server");
  BOOST_REQUIRE_EQUAL(peers.at("west_a").get<int>("ref_count"), 1);
  BOOST_REQUIRE_EQUAL(peers.at("west_b").get<std::string>("segment_id"),
    "west_us");
  BOOST_REQUIRE_EQUAL(peers.at("east_b").get<std::string>("segment_id"),
    "east_us");
  BOOST_REQUIRE_EQUAL(peers.at("east_b").get<int>("ref_count"), 2);

  // One representative for the only remote segment with peers.
  std::map<std::string, std::string> reps;
  for (const auto& entry : pt.get_child("representatives")) {
    BOOST_REQUIRE(entry.first.empty());
    reps.emplace(entry.second.get<std::string>("segment_id"),
      entry.second.get<std::string>("peer_id"));
  }
  BOOST_REQUIRE_EQUAL(reps.size(), 1u);
  BOOST_REQUIRE_EQUAL(reps.at("west_us"), "west_a");
}
