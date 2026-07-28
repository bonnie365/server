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
  const craft::Client::Params params;
  craft::FakeStore state_store;
  craft::Client client { ios, client_id, state_id, leader_tracker, state_store,
    params };
  ClientFixture(const craft::Client::Params& client_params
    = craft::Client::Params { 10 })
    : params { client_params }
  {
    leader_tracker->current_leader_hint(craft::LeaderInfo {
      server_id, craft::Address { "::1", 10001 }, craft::Term { 1 } });
    client.recover();
    BOOST_REQUIRE_EQUAL(client.incarnation(), craft::IncarnationId { 0 });
  }
};

struct RegisteredClientFixture : ClientFixture
{
  RegisteredClientFixture(const craft::Client::Params& client_params
    = craft::Client::Params { 10 })
    : ClientFixture { client_params }
  {
    do_register();
  }

  /* Register the client and complete the handshake with a success
   * result from the server. Can be called again after Client::close()
   * to emulate a reconnect. */
  void do_register()
  {
    const auto expected_incarnation = client.incarnation() + 1;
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
    BOOST_REQUIRE_EQUAL(client.incarnation(), expected_incarnation);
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

struct PipelinedClientFixture : RegisteredClientFixture {
  static constexpr size_t payload_size { 64 };
  PipelinedClientFixture(unsigned int max_pipeline_depth)
    : RegisteredClientFixture { craft::Client::Params { max_pipeline_depth } }
  {
  }

  /* Issue `count` requests of payload_size bytes and return the number
   * of RPCs which reached the io service. Requests which the pipeline
   * holds back in the waiting to send queue are not counted. */
  size_t send_and_count(size_t count)
  {
    const std::vector<craft::Byte> payload(payload_size, 'x');
    for (size_t i { 0 }; i < count; ++i) {
      BOOST_REQUIRE(!client
                       .request(craft::ConstBuffer { payload.data(),
                                  payload.size() },
                         craft::Index { 0 })
                       .is_nil());
    }
    size_t sent { 0 };
    while (ios.pop_rpc().second) {
      ++sent;
    }
    return sent;
  }
};

/* Depth which fits exactly two of the three requests. This is below the
 * RpcPipeline default, so a configuration lost anywhere shows up as a
 * changed number of RPCs in flight. */
struct ShallowPipelineClientFixture : PipelinedClientFixture {
  ShallowPipelineClientFixture()
    : PipelinedClientFixture { 2 * payload_size }
  {
  }
};

/* The pipeline depth given in Client::Params must survive a
 * close()/re-register cycle: close() must not widen a depth which the
 * application deliberately configured below the pipeline default. The
 * client is closed and re-registered on every cluster reconnect, so a
 * depth lost here would serialize the client to a single request in
 * flight for the rest of its lifetime. */
BOOST_FIXTURE_TEST_CASE(client_shallow_pipeline_depth_survives_close,
  ShallowPipelineClientFixture)
{
  BOOST_REQUIRE_EQUAL(send_and_count(3), 2);

  client.close();
  do_register();

  BOOST_REQUIRE_EQUAL(send_and_count(3), 2);
}
