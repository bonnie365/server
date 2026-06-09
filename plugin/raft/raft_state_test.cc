/* Copyright 2025 Codership Oy <http://www.codership.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA */

/**
 * @file raft_state_test.cc
 *
 * @brief Unit tests for the Galera replication state machine
 *
 * The tests inspect how the state reacts to various input events.
 * Each input is translated to zero or more actions through state
 * handler. The test verifies that the expected actions are taken.
 * If the expected action is not taken, or unexpected action is taken,
 * the test fails.
 */

#include "raft_state.h"

#include <boost/test/unit_test.hpp>

struct Raft_state_handler_mock : public Raft_state_handler
{
  bool contains_own_client(const craft::CcEvent &event) const override
  {
    return std::any_of(
        event.clients().begin(), event.clients().end(),
        [this](const auto &client) { return client.id() == own_id; });
  }

  bool is_active_donor_value= false;
  bool is_active_donor() const override { return is_active_donor_value; }

  struct Expect
  {
    /* Set to true if the action is expected to be taken. */
    bool expected{false};
    /* True if the action has been taken. */
    bool called{false};
    void set_called()
    {
      BOOST_REQUIRE(expected);
      BOOST_REQUIRE(!called);
      called= true;
    }
    ~Expect() { BOOST_REQUIRE_EQUAL(called, expected); }
  };

  Expect persist_cc_event_ex;
  void persist_cc_event(
      const std::shared_ptr<const craft::CcEvent> &) override
  {
    persist_cc_event_ex.set_called();
  }

  Expect become_connected_ex;
  void become_connected(
      const std::shared_ptr<const craft::CertifiedEvent> &) override
  {
    become_connected_ex.set_called();
  }

  Expect deliver_primary_ex;
  void deliver_primary(const std::shared_ptr<const craft::CcEvent> &) override
  {
    deliver_primary_ex.set_called();
  }

  Expect deliver_non_primary_ex;
  void
  deliver_non_primary(const std::shared_ptr<const craft::CcEvent> &) override
  {
    deliver_non_primary_ex.set_called();
  }

  Expect deliver_disconnected_ex;
  void deliver_disconnected(craft::Index) override
  {
    deliver_disconnected_ex.set_called();
  }

  Expect become_synced_ex;
  void become_synced() override { become_synced_ex.set_called(); }

  Expect start_reconnect_ex;
  void start_reconnect() override { start_reconnect_ex.set_called(); }

  Expect deliver_client_config_ex;
  void deliver_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override
  {
    deliver_client_config_ex.set_called();
  }

  Expect become_primary_ex;
  void become_primary(const std::shared_ptr<const craft::CcEvent> &) override
  {
    become_primary_ex.set_called();
  }

  Expect apply_event_ex;
  void apply_event(const std::shared_ptr<const craft::Event> &) override
  {
    apply_event_ex.set_called();
  }

  Expect deliver_request_ex;
  void
  deliver_request(const std::shared_ptr<const craft::RequestEvent> &) override
  {
    deliver_request_ex.set_called();
  }

  craft::Id own_id{"node1"};
};

struct Raft_state_fixture
{
  Raft_state_handler_mock handler;

  craft::AdminInfo own_admin{
      handler.own_id, craft::IncarnationId{1},
      craft::StateId{"10000000-0000-0000-0000-000000000000"}, craft::Index{1},
      craft::Clock::Seconds{1}};
  craft::AdminInfo admin2{
      craft::Id{"admin2"}, craft::IncarnationId{2},
      craft::StateId{"20000000-0000-0000-0000-000000000000"}, craft::Index{2},
      craft::Clock::Seconds{1}};

  craft::ClientInfo own_client{
      handler.own_id,
      craft::IncarnationId{1},
      craft::StateId{"10000000-0000-0000-0000-000000000000"},
      craft::Index{3},
      craft::Clock::Seconds{1},
      craft::Buffer{},
      craft::ClientInfo::Capabilities::none};
  craft::ClientInfo client2{
      craft::Id{"client2"},
      craft::IncarnationId{2},
      craft::StateId{"20000000-0000-0000-0000-000000000000"},
      craft::Index{4},
      craft::Clock::Seconds{1},
      craft::Buffer{},
      craft::ClientInfo::Capabilities::none};

  craft::ServerInfo own_server{
      handler.own_id,
      craft::StateId{"10000000-0000-0000-0000-000000000000"},
      1,
      "server",
      craft::Address{"127.0.0.1", 0},
      craft::Index{1},
      craft::Index{5},
      0};
  craft::ServerInfo server2{
      craft::Id{"server2"},
      craft::StateId{"20000000-0000-0000-0000-000000000000"},
      1,
      "server",
      craft::Address{"127.0.0.1", 0},
      craft::Index{1},
      craft::Index{6},
      0};

  craft::Index cur_index{0};
  craft::RpcSeqno cur_seqno{0};

  std::shared_ptr<const craft::CcEvent>
  make_cc_event(const craft::AdminInfoList &admins,
                const craft::ClientInfoList &clients,
                const craft::ServerInfoList &servers)
  {
    /* For the scope of these tests, the only relevant parameters to CcEvents
     * are the index, and the list of admins, clients and servers. */
    auto ret= std::make_shared<craft::CcEvent>(
        ++cur_index, 1, craft::RpcId{handler.own_id, ++cur_seqno},
        craft::CcEvent::origin_role::server, servers, admins, clients,
        craft::Buffer{}, "");
    if (!clients.empty())
    {
      ret->cert_result(craft::Certifier::result::success);
    }
    else
    {
      ret->cert_result(craft::Certifier::result::skip);
    }
    return ret;
  }

  std::shared_ptr<const craft::RequestEvent> make_request_event(
      craft::Certifier::result cert_result= craft::Certifier::result::success)
  {
    auto ret= std::make_shared<craft::RequestEvent>(
        ++cur_index, 1, craft::RpcId{handler.own_id, ++cur_seqno},
        craft::IncarnationId{1}, craft::Id::nil(), craft::Buffer{});
    ret->cert_result(cert_result);
    return ret;
  }
};

/*
 * Disconnected state
 */

BOOST_FIXTURE_TEST_CASE(state_disconnected_handle_cc, Raft_state_fixture)
{
  Raft_disconnected state{handler};
  BOOST_REQUIRE_EXCEPTION(
      state.handle_cc(make_cc_event({own_admin}, {own_client}, {own_server})),
      craft::RuntimeError, [](const craft::RuntimeError &e) {
        return std::string(e.what()) == "Got CC in disconnected state";
      });
}

BOOST_FIXTURE_TEST_CASE(state_disconnected_handle_request, Raft_state_fixture)
{
  Raft_disconnected state{handler};
  BOOST_REQUIRE_NO_THROW(state.handle_request(make_request_event()));
}

/*
 * Connecting state
 */

BOOST_FIXTURE_TEST_CASE(state_connecting_handle_cc_own_admin,
                        Raft_state_fixture)
{
  Raft_connecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connecting_handle_cc_own_client,
                        Raft_state_fixture)
{
  handler.become_connected_ex.expected= true;
  handler.deliver_primary_ex.expected= true;
  handler.become_primary_ex.expected= true;
  handler.become_synced_ex.expected= true;
  Raft_connecting state{handler};
  state.handle_cc(make_cc_event({}, {own_client}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connecting_handle_cc_other_client,
                        Raft_state_fixture)
{
  handler.become_connected_ex.expected= true;
  handler.deliver_primary_ex.expected= true;
  Raft_connecting state{handler};
  state.handle_cc(make_cc_event({}, {client2}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connecting_handle_request, Raft_state_fixture)
{
  handler.become_connected_ex.expected= true;
  handler.deliver_request_ex.expected= true;
  Raft_connecting state{handler};
  state.handle_request(make_request_event());
}

BOOST_FIXTURE_TEST_CASE(state_connecting_handle_request_skip,
                        Raft_state_fixture)
{
  Raft_connecting state{handler};
  state.handle_request(make_request_event(craft::Certifier::result::skip));
}

/*
 * Connected state
 */

BOOST_FIXTURE_TEST_CASE(state_connected_handle_cc_admins, Raft_state_fixture)
{
  handler.persist_cc_event_ex.expected= true;
  Raft_connected state{handler};
  state.handle_cc(make_cc_event({own_admin, admin2}, {}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connected_handle_cc_own_client,
                        Raft_state_fixture)
{
  handler.become_primary_ex.expected= true;
  handler.deliver_primary_ex.expected= true;
  handler.become_synced_ex.expected= true;
  Raft_connected state{handler};
  state.handle_cc(make_cc_event({}, {own_client}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connected_handle_cc_other_client,
                        Raft_state_fixture)
{
  handler.deliver_primary_ex.expected= true;
  Raft_connected state{handler};
  state.handle_cc(make_cc_event({}, {client2}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_connected_cc_own_client_is_active_donor,
                        Raft_state_fixture)
{
  handler.is_active_donor_value= true;
  handler.become_primary_ex.expected= true;
  handler.deliver_primary_ex.expected= true;
  Raft_connected state{handler};
  state.handle_cc(make_cc_event({}, {own_client}, {}));
}

/*
 * Primary state
 */

BOOST_FIXTURE_TEST_CASE(state_primary_handle_cc_own_admin, Raft_state_fixture)
{
  handler.persist_cc_event_ex.expected= true;
  Raft_primary state{handler};
  state.handle_cc(make_cc_event({own_admin}, {}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_primary_handle_cc_own_client, Raft_state_fixture)
{
  handler.deliver_primary_ex.expected= true;
  Raft_primary state{handler};
  state.handle_cc(make_cc_event({}, {own_client}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_primary_handle_cc_no_own_client,
                        Raft_state_fixture)
{
  handler.deliver_non_primary_ex.expected= true;
  handler.start_reconnect_ex.expected= true;
  Raft_primary state{handler};
  state.handle_cc(make_cc_event({}, {client2}, {}));
}

BOOST_FIXTURE_TEST_CASE(state_primary_handle_request, Raft_state_fixture)
{
  handler.deliver_request_ex.expected= true;
  Raft_primary state{handler};
  state.handle_request(make_request_event());
}

/*
 * Paused state
 */

BOOST_FIXTURE_TEST_CASE(state_paused_handle_cc, Raft_state_fixture)
{
  handler.apply_event_ex.expected= true;
  Raft_primary primary{handler};
  Raft_paused state{handler};
  state.m_state_to_return= &primary;
  state.set_up();
  state.handle_cc(make_cc_event({}, {}, {}));
  BOOST_REQUIRE(state.m_pause_queue.size() == 1);
  state.tear_down();
  BOOST_REQUIRE(state.m_pause_queue.empty());
}

BOOST_FIXTURE_TEST_CASE(state_paused_handle_request, Raft_state_fixture)
{
  handler.apply_event_ex.expected= true;
  Raft_primary primary{handler};
  Raft_paused state{handler};
  state.m_state_to_return= &primary;
  state.set_up();
  state.handle_request(make_request_event());
  BOOST_REQUIRE(state.m_pause_queue.size() == 1);
  state.tear_down();
  BOOST_REQUIRE(state.m_pause_queue.empty());
}

/*
 * Disconnecting state
 */
BOOST_FIXTURE_TEST_CASE(
    state_disconnecting_handle_cc_has_own_server_no_admins_no_clients,
    Raft_state_fixture)
{
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({}, {}, {own_server}));
}

BOOST_FIXTURE_TEST_CASE(state_disconnecting_cc_own_server_no_own_client,
                        Raft_state_fixture)
{
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {}, {own_server}));
}

BOOST_FIXTURE_TEST_CASE(
    state_disconnecting_cc_own_server_no_own_client_other_client,
    Raft_state_fixture)
{
  handler.deliver_primary_ex.expected= true;
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {client2}, {own_server}));
}

/* If all servers are removed, the only possible transition is to disconnected
because there is no quorum left. */
BOOST_FIXTURE_TEST_CASE(state_disconnecting_handle_cc_no_servers,
                        Raft_state_fixture)
{
  handler.deliver_disconnected_ex.expected= true;
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {own_client}, {}));
}

/*  No further views should be delivered. */
BOOST_FIXTURE_TEST_CASE(state_disconnecting_handle_cc_other_server,
                        Raft_state_fixture)
{
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {}, {server2}));
}

BOOST_FIXTURE_TEST_CASE(
    state_disconnection_handle_cc_no_own_server_have_own_client,
    Raft_state_fixture)
{
  handler.deliver_primary_ex.expected= true;
  Raft_disconnecting state{handler};
  state.handle_cc(make_cc_event({own_admin}, {own_client}, {server2}));
}

BOOST_FIXTURE_TEST_CASE(state_disconnecting_handle_request, Raft_state_fixture)
{
  handler.deliver_request_ex.expected= true;
  Raft_disconnecting state{handler};
  state.handle_request(make_request_event());
}
