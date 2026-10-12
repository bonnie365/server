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

#include "craft/leader_tracker.hpp"
#include "craft/leader_tracker_rpc.hpp"

#include "craft/mock_io_service.hpp"

#include <boost/test/unit_test.hpp>

struct mock_leader_tracker_handler : public craft::LeaderTrackerHandler {
  virtual void on_leader_change() override
  {
    if (expect_on_leader_change)
      expect_on_leader_change();
  }
  std::function<void()> expect_on_leader_change;
  mock_leader_tracker_handler()
    : expect_on_leader_change()
  {
  }
};

struct leader_tracker_fixture {
  craft::MockIoService io_service;
  craft::Id id;
  mock_leader_tracker_handler handler;
  mock_leader_tracker_handler passive_handler;
  std::shared_ptr<craft::LeaderTracker> leader_tracker_ptr;
  craft::LeaderTracker& leader_tracker;
  leader_tracker_fixture()
    : io_service()
    , id("lt")
    , handler()
    , leader_tracker_ptr(
        std::make_shared<craft::LeaderTracker>(io_service, id, "test"))
    , leader_tracker(*leader_tracker_ptr)
  {
    leader_tracker.register_handler(&handler);
    leader_tracker.reset_timer(&handler);
    leader_tracker.register_passive_handler(&passive_handler);
  }
  ~leader_tracker_fixture() {
    leader_tracker.deregister_handler(&handler);
    leader_tracker.deregister_handler(&passive_handler);
  }

  craft::Service make_service(const craft::Id& service_id, const std::string& name)
  {
    return craft::Service { service_id, name, craft::Address {}, false, craft::SegmentId {} };
  }
};

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_on_connect_no_server, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"admin"}, "admin") };
  bool called { false };
  handler.expect_on_leader_change = [&called]() { called = true; };
  leader_tracker.on_connect(services);
  BOOST_REQUIRE(! called);
  BOOST_REQUIRE(leader_tracker.current_leader().id().is_nil());
  BOOST_REQUIRE(! io_service.pop_rpc().second);
}

static void post_on_connect_common(craft::LeaderTracker& leader_tracker,
  craft::MockIoService& io_service, const craft::Id& target_server)
{
  while (true) {
    craft::Id target_id;
    std::shared_ptr<const craft::Rpc> rpc;
    std::tie(target_id, rpc) = io_service.pop_rpc();
    if (! rpc)
      break;
    if (target_id != target_server)
      continue;

    BOOST_REQUIRE(rpc->type() == craft::Rpc::leader_request_call);
    BOOST_REQUIRE(io_service.timers_set() == 1);

    auto lrr { std::make_shared<craft::LeaderRequestResult>(target_server,
      rpc->rpc_id(),
      craft::LeaderInfo(target_server, craft::Address {}, craft::Term(1))) };
    leader_tracker.on_recv(lrr);
    BOOST_REQUIRE(leader_tracker.current_leader().id() == target_server);
  }
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_on_connect_local_server, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server"}, "server") };
  bool handler_called { false };
  handler.expect_on_leader_change = [&handler_called, this]() {
    BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server"));
    handler_called = true;
  };
  bool passive_handler_called { false };
  passive_handler.expect_on_leader_change = [&passive_handler_called, this]() {
    BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server"));
    passive_handler_called = true;
  };
  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };
  leader_tracker.on_connect(services);
  // Should not call handler yet, send leader_request_call
  BOOST_REQUIRE(! handler_called);
  // Local server, connect should not be called
  BOOST_REQUIRE(! connect_called);
  BOOST_REQUIRE(leader_tracker.current_leader().id().is_nil());
  post_on_connect_common(leader_tracker, io_service, craft::Id("server"));
  BOOST_REQUIRE(handler_called);
  BOOST_REQUIRE(passive_handler_called);
  // Connect should not be called for local server
  BOOST_REQUIRE(! connect_called);
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_on_connect_remote_server, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server"}, "server") };
  bool handler_called { false };
  handler.expect_on_leader_change = [&handler_called, this]() {
    BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server"));
    handler_called = true;
  };
  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };
  leader_tracker.on_connect(services);

  // Should not call handler yet, send leader_request_call
  BOOST_REQUIRE(! handler_called);
  // Just connected, connect should not be called even if remote server
  BOOST_REQUIRE(! connect_called);
  BOOST_REQUIRE(leader_tracker.current_leader().id().is_nil());
  post_on_connect_common(leader_tracker, io_service, craft::Id("server"));
  BOOST_REQUIRE(handler_called);
  // Already connected, connect should not be called
  BOOST_REQUIRE(! connect_called);
}

BOOST_FIXTURE_TEST_CASE(leader_tracker_on_connect_twice, leader_tracker_fixture)
{
  bool handler_called { false };
  handler.expect_on_leader_change = [&handler_called, this]() {
    BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
    handler_called = true;
  };
  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };
  craft::ServiceList services { make_service({"server1"}, "server") };
  leader_tracker.on_connect(services);
  BOOST_REQUIRE(! handler_called);
  BOOST_REQUIRE(! connect_called);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(handler_called);
  // Already connected, connect should not be called
  BOOST_REQUIRE(! connect_called);

  handler_called = false;
  connect_called = false;

  services = craft::ServiceList { make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(! handler_called);
  BOOST_REQUIRE(! connect_called);
  BOOST_REQUIRE(! io_service.pop_rpc().second);
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_on_disconncet_local_server, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server") };
  // Checks covered by leader_tracker_on_connect_local_server
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  services = craft::ServiceList { make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));

  bool handler_called = false;
  handler.expect_on_leader_change = [&handler_called]() {
    handler_called = true;
  };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change = [&passive_handler_called]() {
    passive_handler_called = true;
  };

  // Disconnecting server1 should make leader tracker to move current
  // leader to server2.
  services = craft::ServiceList { make_service({"server1"}, "server") };
  leader_tracker.on_disconnect(services);
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server2"));
  BOOST_REQUIRE(handler_called);
  // We don't want passive observers to see the leader change when
  // disconnecting the current leader because the new leader is just
  // a guess which active handlers will try to verify
  BOOST_REQUIRE(!passive_handler_called);
}

/* When update_cluster_addresses() has supplied an authoritative list,
 * the periodic reconnect timer must keep re-issuing cluster_connect()
 * to every address. This is what re-establishes follower-to-follower
 * (non-leader) links after transient disconnects. */
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_reconnect_timer_reissues_cluster_connect,
  leader_tracker_fixture)
{
  const craft::Address addr1 { "127.0.0.1", 10001 };
  const craft::Address addr2 { "127.0.0.1", 10002 };
  leader_tracker.update_cluster_addresses({ addr1, addr2 });

  /* update_cluster_addresses() fires cluster_connect once per address
   * synchronously. Drain the queue. */
  std::set<craft::Address> initial;
  while (true) {
    auto a = io_service.pop_connect();
    if (a.empty()) {
      break;
    }
    initial.insert(a);
  }
  BOOST_REQUIRE_EQUAL(initial.size(), 2);

  /* Fire the reconnect timer. It should re-issue cluster_connect() for
   * every authoritative address and then re-arm itself. */
  io_service.clock.inc_time(
    io_service.timers_next_expiration() - io_service.clock_source().cur_time());
  io_service.run_one();

  std::set<craft::Address> reissued;
  while (true) {
    auto a = io_service.pop_connect();
    if (a.empty()) {
      break;
    }
    reissued.insert(a);
  }
  BOOST_REQUIRE_EQUAL(reissued.count(addr1), 1);
  BOOST_REQUIRE_EQUAL(reissued.count(addr2), 1);

  /* Re-arming: the timer is active again after firing. */
  BOOST_REQUIRE_EQUAL(io_service.timers_set(), 1);
}

/* When update_cluster_addresses() has supplied an authoritative address
 * list, on_disconnect() must not prune the observed servers — the
 * disconnect may be transient and we keep the full set so that reconnect
 * and broadcast paths target every expected peer. */
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_on_disconnect_keeps_servers_when_addresses_set,
  leader_tracker_fixture)
{
  leader_tracker.update_cluster_addresses(
    { craft::Address { "127.0.0.1", 10001 },
      craft::Address { "127.0.0.1", 10002 } });

  craft::ServiceList services {
    craft::Service {
      craft::Id("server1"), "server", { "127.0.0.1", 10001 }, false,
      craft::SegmentId {}},
    craft::Service {
      craft::Id("server2"), "server", { "127.0.0.1", 10002 }, false,
      craft::SegmentId {}}
  };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));

  bool handler_called { false };
  handler.expect_on_leader_change
    = [&handler_called]() { handler_called = true; };

  /* Disconnect the current leader. With the authoritative address list
   * the entry must not be removed and the leader must not change. */
  leader_tracker.on_disconnect(craft::ServiceList { craft::Service {
    craft::Id("server1"), "server", { "127.0.0.1", 10001 }, false,
      craft::SegmentId {} } });

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(! handler_called);
  /* server1 still in the broadcast group because servers_ was not pruned. */
  const auto group
    = leader_tracker.broadcast_group(craft::Id { "server2" });
  BOOST_REQUIRE_EQUAL(group.count(craft::Id("server1")), 1);
  BOOST_REQUIRE_EQUAL(group.count(craft::Id("server2")), 1);
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_current_leader_hint, leader_tracker_fixture)
{
  craft::ServiceList services {
    make_service({"server1"}, "server"),
    make_service({"server2"}, "server")
  };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));

  bool handler_called = false;
  handler.expect_on_leader_change = [&handler_called]() {
    handler_called = true;
  };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change = [&passive_handler_called]() {
    passive_handler_called = true;
  };

  // Updating the current leader via current_leader_hint() should
  // change current leader. Note that the term for the first leader
  // is set to 1 in post_on_connect_common(), so we need to use term 2
  // to update it.
  leader_tracker.current_leader_hint(
    craft::LeaderInfo(craft::Id("server2"), {}, craft::Term(2)));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server2"));
  BOOST_REQUIRE(handler_called);
  BOOST_REQUIRE(passive_handler_called);
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_current_leader_hint_lower_term, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({ "server1" }, "server"),
    make_service({ "server2" }, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));

  bool handler_called = false;
  handler.expect_on_leader_change = [&handler_called]() {
    handler_called = true;
  };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change = [&passive_handler_called]() {
    passive_handler_called = true;
  };
  // Updating the current leader via current_leader_hint() with lower term
  // should not change current leader.
  leader_tracker.current_leader_hint(
    craft::LeaderInfo(craft::Id("server2"), {}, craft::Term(0)));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(!handler_called);
  BOOST_REQUIRE(!passive_handler_called);
}

BOOST_FIXTURE_TEST_CASE(leader_tracker_timer_expired, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server"),
    make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  leader_tracker.reset_timer(nullptr);
  BOOST_REQUIRE(io_service.timers_set() == 1);

  io_service.clock.inc_time(
    io_service.timers_next_expiration() - io_service.clock_source().cur_time());
  io_service.run_one();
  // Timer expiration re-probes for the leader but no longer nulls
  // current_leader_; on_disconnect handles session loss and visit(LRR)
  // promotes a higher-term leader. current_leader_ stays at server1.
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
}

// Same-(id, term) re-visit passes the guard. Handlers fire (needed for
// pipeline restart on transient disconnects) but current_leader_ is
// unchanged.
// STEPS:
// - Bring current_leader_ to (server1, term=1).
// - Deliver a second LRR with the same (id, term).
// - Assert current_leader_ is unchanged.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_same_id_term_kept, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(1));

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"), craft::Address {}, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(1));
}

// The strict-less-than guard drops LRRs with a stale term without
// touching current_leader_ or firing handlers.
// STEPS:
// - Bring current_leader_ to (server1, term=2) via current_leader_hint.
// - Deliver an LRR with term=1 pointing at server2.
// - Assert current_leader_ unchanged and handlers not notified.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_lower_term_dropped, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server"),
    make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  leader_tracker.current_leader_hint(
    craft::LeaderInfo(craft::Id("server1"), craft::Address {}, craft::Term(2)));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(2));

  bool handler_called = false;
  handler.expect_on_leader_change
    = [&handler_called]() { handler_called = true; };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change
    = [&passive_handler_called]() { passive_handler_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server2"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server2"), craft::Address {}, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(2));
  BOOST_REQUIRE(!handler_called);
  BOOST_REQUIRE(!passive_handler_called);
}

// Same-term but different leader id passes the strict-less-than guard
// (behaviour change vs the previous <= guard, which would have dropped it).
// STEPS:
// - Bring current_leader_ to (server1, term=1).
// - Deliver an LRR pointing at server2 with the same term.
// - Assert current_leader_ moves to server2 and handlers fire.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_same_term_different_id, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server"),
    make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));

  bool handler_called = false;
  handler.expect_on_leader_change
    = [&handler_called]() { handler_called = true; };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change
    = [&passive_handler_called]() { passive_handler_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server2"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server2"), craft::Address {}, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server2"));
  BOOST_REQUIRE(handler_called);
  BOOST_REQUIRE(passive_handler_called);
}

// Same (id, term) but a different reported address updates the stored
// address while the log-line dedup keeps the line silent.
// STEPS:
// - Bring current_leader_ to (server1, term=1, addr=A).
// - Deliver an LRR with (server1, term=1, addr=B).
// - Assert current_leader_ address is now B and the leader id/term are
//   unchanged.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_same_id_term_address_refresh, leader_tracker_fixture)
{
  const craft::Address addr_a { "127.0.0.1", 10001 };
  const craft::Address addr_b { "127.0.0.1", 10099 };
  craft::ServiceList services { craft::Service {
    craft::Id("server1"), "server", addr_a, false, craft::SegmentId {} } };
  leader_tracker.on_connect(services);
  auto lrr_a = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"), addr_a, craft::Term(1)));
  leader_tracker.on_recv(lrr_a);
  BOOST_REQUIRE(leader_tracker.current_leader().address() == addr_a);

  auto lrr_b = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"), addr_b, craft::Term(1)));
  leader_tracker.on_recv(lrr_b);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(1));
  BOOST_REQUIRE(leader_tracker.current_leader().address() == addr_b);
}

// Higher-term LRR promotes a new leader through the on_recv path
// (complementing the current_leader_hint variant already covered).
// STEPS:
// - Bring current_leader_ to (server1, term=1).
// - Deliver an LRR with (server2, term=2).
// - Assert current_leader_ moves to (server2, term=2) and handlers fire.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_higher_term_promotes, leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server"),
    make_service({"server2"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(1));

  bool handler_called = false;
  handler.expect_on_leader_change
    = [&handler_called]() { handler_called = true; };
  bool passive_handler_called = false;
  passive_handler.expect_on_leader_change
    = [&passive_handler_called]() { passive_handler_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server2"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server2"), craft::Address {}, craft::Term(2)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server2"));
  BOOST_REQUIRE(leader_tracker.current_leader().term() == craft::Term(2));
  BOOST_REQUIRE(handler_called);
  BOOST_REQUIRE(passive_handler_called);
}

// A LeaderRequestResult already in flight when tracking is stopped must
// not trigger a fresh cluster_connect(): nothing ever closes that
// connection, which is what hung mariadb-raft-sst's own ios.run() in the
// field (MGL-199) -- stop_tracking() and cluster_disconnect() had already
// run, so the new connection outlived every teardown that was supposed to
// end the process.
// STEPS:
// - Bring current_leader_ to (server1, term=1), connected.
// - Stop tracking: stop_tracking() then on_disconnect() for server1,
//   matching sst.cpp's own teardown order.
// - Deliver a late LRR for the same (server1, term=1).
// - Assert cluster_connect() is not called.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_after_tracking_stopped_does_not_reconnect,
  leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));

  leader_tracker.stop_tracking();
  leader_tracker.on_disconnect(services);

  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"), craft::Address {}, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(! connect_called);
}

// mraft::Server's own tracker never calls update_cluster_addresses() or
// stop_tracking(): it connects once per --cluster-address itself
// (server.cpp) and relies on visit() to open a connection to a leader it
// only learns about from a LeaderRequestResult -- joining via a
// follower's address only is exactly this case. cluster_addresses_ is
// therefore always empty for this tracker, and must not be mistaken for
// "tracking was stopped".
// STEPS:
// - Fixture never calls update_cluster_addresses() or stop_tracking();
//   cluster_addresses_ stays empty for the whole test.
// - Deliver an LRR naming a leader not yet in servers_.
// - Assert cluster_connect() is called.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_connects_when_addresses_never_set,
  leader_tracker_fixture)
{
  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"),
      craft::Address { "127.0.0.1", 10001 }, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));
  BOOST_REQUIRE(connect_called);
}

// A caller that uses update_cluster_addresses({}) for a transient "no
// addresses right now" state -- e.g. a long-running tracker reacting to a
// cluster config-change event, as opposed to sst.cpp's one-way shutdown
// -- must still get a reconnect from visit(): only stop_tracking() is a
// permanent "done with this tracker" signal, not any call that happens to
// pass an empty list.
// STEPS:
// - Bring current_leader_ to (server1, term=1), connected.
// - update_cluster_addresses({}) without stop_tracking(), then
//   on_disconnect() for server1 (as a real caller would when its address
//   list is temporarily empty).
// - Deliver a late LRR for the same (server1, term=1).
// - Assert cluster_connect() is called.
BOOST_FIXTURE_TEST_CASE(
  leader_tracker_visit_reconnects_after_transient_empty_address_list,
  leader_tracker_fixture)
{
  craft::ServiceList services { make_service({"server1"}, "server") };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id("server1"));
  BOOST_REQUIRE(leader_tracker.current_leader().id() == craft::Id("server1"));

  leader_tracker.update_cluster_addresses({});
  leader_tracker.on_disconnect(services);

  bool connect_called { false };
  io_service.expect_connect
    = [&connect_called](const auto&, const auto&) { connect_called = true; };

  auto lrr = std::make_shared<craft::LeaderRequestResult>(
    craft::Id("server1"), craft::RpcId {},
    craft::LeaderInfo(craft::Id("server1"), craft::Address {}, craft::Term(1)));
  leader_tracker.on_recv(lrr);

  BOOST_REQUIRE(connect_called);
}

BOOST_FIXTURE_TEST_CASE(leader_tracker_broadcast_group_empty, leader_tracker_fixture)
{
  craft::ServiceList services { craft::Service { craft::Id("server1"), "server",
                                  { "127.0.0.1", 10001 }, false, craft::SegmentId {}},
    craft::Service {
      craft::Id("server2"), "server", { "127.0.0.1", 10002 }, false , craft::SegmentId {}} };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id { "server1" });
  BOOST_REQUIRE_EQUAL(
    leader_tracker.current_leader().id(), craft::Id("server1"));

  /* The server1 is both the leader and the closest one, should get empty
  * broadcast group. */
  const auto broadcast_group
    = leader_tracker.broadcast_group(craft::Id { "server1" });
  BOOST_REQUIRE_EQUAL(broadcast_group.empty(), true);
}

BOOST_FIXTURE_TEST_CASE(
  leader_tracker_broadcast_group_all, leader_tracker_fixture)
{
  craft::ServiceList services { craft::Service { craft::Id("server1"), "server",
                                  { "127.0.0.1", 10001 }, false, craft::SegmentId {}},
    craft::Service {
      craft::Id("server2"), "server", { "127.0.0.1", 10002 }, false, craft::SegmentId {}} };
  leader_tracker.on_connect(services);
  post_on_connect_common(leader_tracker, io_service, craft::Id { "server1" });
  BOOST_REQUIRE_EQUAL(
    leader_tracker.current_leader().id(), craft::Id("server1"));

  /* The server1 is both the leader and the closest one, should get empty
   * broadcast group. */
  const auto broadcast_group
    = leader_tracker.broadcast_group(craft::Id { "server2" });
  BOOST_REQUIRE_EQUAL(broadcast_group.size(), 2);
  BOOST_REQUIRE_EQUAL(broadcast_group.count(craft::Id{"server1"}), 1);
  BOOST_REQUIRE_EQUAL(broadcast_group.count(craft::Id{"server2"}), 1);
}
