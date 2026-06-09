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

#include "craft/client_rpc.hpp"

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(register_client_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 4 };
  craft::IncarnationId incarnation { 1 };
  craft::ClientInfo info { id, incarnation, state_id, 1,
    craft::Clock::duration(std::chrono::seconds(10)),
    craft::ConstBuffer { "app", 3 },
    craft::ClientInfo::Capabilities::result_reconstruction };
  craft::RegisterClientCall call { id, state_id, incarnation, info };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::RegisterClientCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call.rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call.incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call.client_info(), read_call.client_info());
}

BOOST_AUTO_TEST_CASE(register_client_result_success_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::RegisterClientResult result { id, rpc_id, incarnation, 1,
    craft::RegisterClientResult::error_code::success };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::RegisterClientResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.session_token(), read_result.session_token());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
}

BOOST_AUTO_TEST_CASE(register_client_result_not_a_leader_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::LeaderInfo leader { id, craft::Address { "127.0.0.1", 1234 }, 1 };
  craft::RegisterClientResult result { id, rpc_id, incarnation,
    craft::RegisterClientResult::error_code::not_a_leader, leader };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::RegisterClientResult read_result;
  read_result.read_capnp(reader);
  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.session_token(), read_result.session_token());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
  BOOST_REQUIRE_EQUAL(result.leader(), read_result.leader());
}

BOOST_AUTO_TEST_CASE(register_client_result_already_registered_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::RegisterClientResult result { id, rpc_id, incarnation, 1,
    craft::RegisterClientResult::error_code::already_registered };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::RegisterClientResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.session_token(), read_result.session_token());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
}

BOOST_AUTO_TEST_CASE(deregister_client_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::ClientCallParams params { id, state_id, rpc_id, incarnation, id, 0 };
  craft::DeregisterClientCall call { params };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::DeregisterClientCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call.rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call.incarnation(), read_call.incarnation());
}

BOOST_AUTO_TEST_CASE(deregister_client_result_success_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::DeregisterClientResult result { id, rpc_id, incarnation,
    craft::DeregisterClientResult::error_code::success };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::DeregisterClientResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
}

BOOST_AUTO_TEST_CASE(deregister_client_result_not_a_leader_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::LeaderInfo leader { id, craft::Address { "127.0.0.1", 1234 }, 1 };
  craft::DeregisterClientResult result { id, rpc_id, incarnation,
    craft::DeregisterClientResult::error_code::not_a_leader, leader };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::DeregisterClientResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
  BOOST_REQUIRE_EQUAL(result.leader(), read_result.leader());
}

BOOST_AUTO_TEST_CASE(client_request_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::Id proximate_server { "prox_server" };
  craft::ClientRequestCall call { id, state_id, rpc_id, incarnation,
    proximate_server, 0, craft::ConstBuffer { "request", 6 },
    craft::Index { 42 } };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientRequestCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call.rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call.incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call.proximate_server(), read_call.proximate_server());
  BOOST_REQUIRE_EQUAL(call.broadcast(), read_call.broadcast());
  BOOST_REQUIRE_EQUAL(call.last_handled_result(), read_call.last_handled_result());
  BOOST_REQUIRE_EQUAL(call.last_committed_index(), read_call.last_committed_index());
  BOOST_REQUIRE_EQUAL(call.request(), read_call.request());
}

BOOST_AUTO_TEST_CASE(client_request_call_with_broadcast_group_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::Id proximate_server { "prox_server" };
  craft::ClientRequestCall call { id, state_id, rpc_id, incarnation,
    proximate_server, 0, craft::ConstBuffer { "request", 6 },
    craft::Index {} };
  call.set_broadcast(true);
  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientRequestCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call.rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call.incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call.proximate_server(), read_call.proximate_server());
  BOOST_REQUIRE_EQUAL(call.broadcast(), read_call.broadcast());
  BOOST_REQUIRE_EQUAL(call.last_handled_result(), read_call.last_handled_result());
  BOOST_REQUIRE_EQUAL(call.last_committed_index(), read_call.last_committed_index());
  BOOST_REQUIRE_EQUAL(call.request(), read_call.request());
}


BOOST_AUTO_TEST_CASE(client_request_result_success_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::ClientRequestResult result { id, rpc_id, incarnation,
    craft::ClientRequestResult::error_code::success };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientRequestResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
}

BOOST_AUTO_TEST_CASE(client_request_result_not_a_leader_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::LeaderInfo leader { id, craft::Address { "127.0.0.1", 1234 }, 1 };
  craft::ClientRequestResult result { id, rpc_id, incarnation, leader,
    craft::ClientRequestResult::error_code::not_a_leader };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientRequestResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.ec(), read_result.ec());
  BOOST_REQUIRE_EQUAL(result.leader(), read_result.leader());
}

BOOST_AUTO_TEST_CASE(client_desync_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::ClientCallParams params { id, state_id, rpc_id, incarnation, id, 0 };

  auto call = craft::ClientConfigCall::make_desync(params);

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call->write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientConfigCall read_call;
  read_call.read_capnp(reader);


  BOOST_REQUIRE_EQUAL(call->id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call->state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call->rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call->incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call->proximate_server(), read_call.proximate_server());
  BOOST_REQUIRE_EQUAL(call->last_handled_result(), read_call.last_handled_result());

  struct Handler : craft::ClientConfigCall::Handler {
    void handle_desync() override { called_desync = true; }
    void handle_resync() override { BOOST_FAIL("handle_resync called"); }
    bool called_desync { false };
  };

  Handler handler;
  call->handle(handler);
  BOOST_REQUIRE(handler.called_desync);
}

BOOST_AUTO_TEST_CASE(client_resync_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::ClientCallParams params { id, state_id, rpc_id, incarnation, id, 0 };

  auto call = craft::ClientConfigCall::make_resync(params);

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call->write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientConfigCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call->id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call->state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call->rpc_id(), read_call.rpc_id());
  BOOST_REQUIRE_EQUAL(call->incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call->proximate_server(), read_call.proximate_server());
  BOOST_REQUIRE_EQUAL(call->last_handled_result(), read_call.last_handled_result());

  struct Handler : craft::ClientConfigCall::Handler {
    void handle_desync() override { BOOST_FAIL("handle_desync called"); }
    void handle_resync() override { called_resync = true; }
    bool called_resync { false };
  };

  Handler handler;
  call->handle(handler);
  BOOST_REQUIRE(handler.called_resync);
}

BOOST_AUTO_TEST_CASE(client_config_result_success_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::LeaderInfo leader { id, craft::Address { "127.0.0.1", 1234 }, 1 };
  craft::ClientResultParams params { id, rpc_id, incarnation, leader };
  craft::ClientConfigResult result { params, craft::ClientConfigResult::ErrorCode::success };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientConfigResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.error_code(), read_result.error_code());
}

BOOST_AUTO_TEST_CASE(client_config_result_not_a_leader_capnp)
{
  craft::Id id { "id" };
  craft::RpcId rpc_id { id, 0 };
  craft::IncarnationId incarnation { 1 };
  craft::LeaderInfo leader { id, craft::Address { "127.0.0.1", 1234 }, 1 };
  craft::ClientResultParams params { id, rpc_id, incarnation, leader };
  craft::ClientConfigResult result { params, craft::ClientConfigResult::ErrorCode::not_a_leader };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  result.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientConfigResult read_result;
  read_result.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(result.id(), read_result.id());
  BOOST_REQUIRE_EQUAL(result.rpc_id(), read_result.rpc_id());
  BOOST_REQUIRE_EQUAL(result.incarnation(), read_result.incarnation());
  BOOST_REQUIRE_EQUAL(result.error_code(), read_result.error_code());
  BOOST_REQUIRE_EQUAL(result.leader(), read_result.leader());
}

BOOST_AUTO_TEST_CASE(client_feedback_call_capnp)
{
  craft::Id id { "id" };
  craft::StateId state_id = craft::StateId::random();
  craft::IncarnationId incarnation { 1 };
  craft::Index last_committed { 42 };
  craft::ClientFeedbackCall call { id, incarnation, state_id, last_committed };

  capnp::MallocMessageBuilder message;
  auto builder = message.initRoot<craftp::Rpc>();
  call.write_capnp(builder);
  auto reader = builder.asReader();
  craft::ClientFeedbackCall read_call;
  read_call.read_capnp(reader);

  BOOST_REQUIRE_EQUAL(call.id(), read_call.id());
  BOOST_REQUIRE_EQUAL(call.state_id(), read_call.state_id());
  BOOST_REQUIRE_EQUAL(call.incarnation(), read_call.incarnation());
  BOOST_REQUIRE_EQUAL(call.last_committed(), read_call.last_committed());
}
