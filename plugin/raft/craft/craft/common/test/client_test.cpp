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

#include "craft/client.hpp"
#include "craft/capnp_helpers.hpp"
#include "craft/client_rpc.hpp"
#include "craft/mock_io_service.hpp"

#include "craft/logger.hpp"
#include "disable_warnings.hpp"
#include "craft/fake_store.hpp"
#include "runtime_assert.hpp"


#include <boost/test/unit_test.hpp>

struct ClientFixture {
  craft::MockIoService ios;
  const craft::Id server_id { "server" };
  const craft::Id client_id { "client" };
  const craft::StateId state_id { "10000000-0000-0000-0000-000000000000" };
  std::shared_ptr<craft::LeaderTracker> leader_tracker {
    std::make_shared<craft::LeaderTracker>(ios, craft::Id { "lt" }, "")
  };
  const craft::Client::Params params { 10 };
  craft::FakeStore state_store;
  craft::Client client { ios, client_id, state_id, leader_tracker, state_store,
    params };
  ClientFixture()
  {
    leader_tracker->current_leader_hint(craft::LeaderInfo {
      server_id, craft::Address { "::1", 10001 }, craft::Term { 1 } });
    client.recover();
    BOOST_REQUIRE_EQUAL(client.incarnation(), craft::IncarnationId { 0 });
  }
};

struct RegisteredClientFixture : ClientFixture
{
  RegisteredClientFixture() {
    bool registered = false;
    client.register_client([&registered](auto status)
    {
      BOOST_REQUIRE_EQUAL(status, craft::Client::success);
      registered = true;
    }, craft::Client::SessionParams{});
    craft::Id target;
    std::shared_ptr<const craft::Rpc> call;
    std::tie(target, call) = ios.pop_rpc();
    BOOST_REQUIRE(call);
    BOOST_REQUIRE_EQUAL(target, server_id);
    BOOST_REQUIRE_EQUAL(call->type(), craft::Rpc::register_client_call);
    client.on_rpc(craft::RegisterClientResult { server_id, call->rpc_id(),
      client.incarnation(), craft::Index { 10 },
      craft::RegisterClientResult::success });

    BOOST_REQUIRE_EQUAL(registered, true);
    BOOST_REQUIRE_EQUAL(client.incarnation(), craft::IncarnationId{1});
  }
};

BOOST_AUTO_TEST_CASE(client_test_persistent_state)
{
  craft::FakeStore persistent_store;
  craft::ClientPersistentState write_state(persistent_store, "client");
  write_state.write(craft::Id("client"), craft::IncarnationId(3));

  craft::ClientPersistentState read_state(persistent_store, "client");
  read_state.read();
  BOOST_REQUIRE(read_state.id() == craft::Id("client"));
  BOOST_REQUIRE(read_state.incarnation().get() == 3);
  persistent_store.destroy();
}

BOOST_AUTO_TEST_CASE(client_persistent_state_not_present)
{
  craft::FakeStore persistent_store;
  craft::ClientPersistentState write_state(persistent_store, "fake");
  write_state.write(craft::Id("id"), craft::IncarnationId(3));

  craft::ClientPersistentState read_state(persistent_store, "client");
  BOOST_REQUIRE_EXCEPTION(
    read_state.read(), craft::FileNotFound, [](const auto&) { return true; });
}

BOOST_FIXTURE_TEST_CASE(client_desync, RegisteredClientFixture)
{
  client.desync();
  craft::Id target;
  std::shared_ptr<const craft::Rpc> call;
  std::tie(target, call) = ios.pop_rpc();
  BOOST_REQUIRE(call);
  BOOST_REQUIRE_EQUAL(call->type(), craft::Rpc::client_config_call);
  BOOST_REQUIRE_EQUAL(target, server_id);
}

BOOST_FIXTURE_TEST_CASE(client_resync, RegisteredClientFixture)
{
  client.resync();
  craft::Id target;
  std::shared_ptr<const craft::Rpc> call;
  std::tie(target, call) = ios.pop_rpc();
  BOOST_REQUIRE(call);
  BOOST_REQUIRE_EQUAL(call->type(), craft::Rpc::client_config_call);
  BOOST_REQUIRE_EQUAL(target, server_id);
}

/* Client::request() must reject a payload that, with the framing
 * reserve, would exceed the cluster-wide max message size and emit
 * no RPC. The caller-visible signal is an empty (nil) RpcId. */
BOOST_FIXTURE_TEST_CASE(client_request_rejects_oversized, RegisteredClientFixture)
{
  /* Build a buffer whose size + framing reserve exceeds the cap. The
   * absolute payload is not allocated here -- ConstBuffer is just a
   * (data, size) view, so we can claim a size without owning memory. */
  static constexpr size_t huge_size
    = craft::max_message_payload_bytes;
  craft::ConstBuffer huge { nullptr, huge_size };

  const auto rpc_id = client.request(huge, craft::Index { 0 });
  BOOST_REQUIRE(rpc_id.is_nil());

  /* No call must have been queued. */
  craft::Id target;
  std::shared_ptr<const craft::Rpc> call;
  std::tie(target, call) = ios.pop_rpc();
  BOOST_REQUIRE(!call);
}

BOOST_FIXTURE_TEST_CASE(client_read_request_rejects_oversized,
  RegisteredClientFixture)
{
  static constexpr size_t huge_size
    = craft::max_message_payload_bytes;
  craft::ConstBuffer huge { nullptr, huge_size };

  const auto rpc_id = client.read_request(huge, craft::Index { 0 });
  BOOST_REQUIRE(rpc_id.is_nil());

  craft::Id target;
  std::shared_ptr<const craft::Rpc> call;
  std::tie(target, call) = ios.pop_rpc();
  BOOST_REQUIRE(!call);
}
