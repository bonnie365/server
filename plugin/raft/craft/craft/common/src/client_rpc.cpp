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
#include "craft/io_service_handler.hpp"

#include "runtime_assert.hpp"

#include "craft/capnp_helpers.hpp"

#include <capnp/pretty-print.h>
#include <kj/exception.h>

/*
 * Register Client Call
 */
void craft::RegisterClientCall::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initRegisterClientCall();
  builder.setSource(id_reader(id_));
  builder.setStateId(state_id_reader(state_id_));
  builder.setIncarnation(incarnation_.get());
  auto info_builder = builder.getInfo();
  info_.write_capnp(info_builder);
}

void craft::RegisterClientCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getRegisterClientCall();
  id_ = read_id(reader.getSource());
  state_id_ = read_state_id(reader.getStateId());
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  rpc_id_ = RpcId(id_, 0);
  auto info_reader = reader.getInfo();
  info_.read_capnp(info_reader);
}

/*
 * Register Client Result
 */

std::shared_ptr<craft::RegisterClientResult>
craft::RegisterClientResult::make_already_registered(
  const RegisterClientCall& call, const Id& source_id)
{
  return std::make_shared<RegisterClientResult>(source_id, call.rpc_id(),
    call.incarnation(), 0, error_code::already_registered);
}

void craft::RegisterClientResult::do_write_capnp(
  craftp::Rpc::Builder& root) const
{
  auto builder = root.initRegisterClientResult();
  builder.setSource(id_reader(id_));
  builder.setRpcSource(id_reader(rpc_id_.id()));
  builder.setIncarnation(incarnation_.get());
  builder.setSessionToken(session_token_.get());
  builder.setErrorCode(craftp::RegisterClientResult::ErrorCode(ec_));
  if (ec_ == error_code::not_a_leader) {
    auto leader_builder = builder.getLeaderInfo();
    write_leader_info(leader_, leader_builder);
  }
}

void craft::RegisterClientResult::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getRegisterClientResult();
  id_ = read_id(reader.getSource());
  rpc_id_ = RpcId { read_id(reader.getRpcSource()), 0 };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  session_token_ = reader.getSessionToken();
  ec_ = error_code(reader.getErrorCode());
  if (reader.hasLeaderInfo()) {
    auto leader = reader.getLeaderInfo();
    leader_ = LeaderInfo { read_id(leader.getId()),
      Address { leader.getAddress().getIp(), leader.getAddress().getPort() },
      leader.getTerm() };
  } else {
    leader_ = LeaderInfo {};
  }
}

/*
 * Unregister Client Call
 */
void craft::DeregisterClientCall::do_write_capnp(
  craftp::Rpc::Builder& root) const
{
  auto builder = root.initDeregisterClientCall();
  builder.setSource(id_reader(id_));
  builder.setStateId(state_id_reader(state_id_));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
}

void craft::DeregisterClientCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getDeregisterClientCall();
  id_ = read_id(reader.getSource());
  state_id_ = read_state_id(reader.getStateId());
  rpc_id_ = RpcId { id_, reader.getRpcSeqno() };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
}

/*
 * Unregister client result
 */
void craft::DeregisterClientResult::do_write_capnp(
  craftp::Rpc::Builder& root) const
{
  auto builder = root.initDeregisterClientResult();
  builder.setSource(id_reader(id_));
  builder.setRpcSource(id_reader(rpc_id_.id()));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
  builder.setErrorCode(craftp::DeregisterClientResult::ErrorCode(ec_));
  if (ec_ == error_code::not_a_leader) {
    auto leader_builder = builder.getLeaderInfo();
    write_leader_info(leader_, leader_builder);
  }
}

void craft::DeregisterClientResult::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getDeregisterClientResult();
  id_ = read_id(reader.getSource());
  rpc_id_ = RpcId { id_, reader.getRpcSeqno() };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  ec_ = error_code(reader.getErrorCode());
  if (reader.hasLeaderInfo()) {
    leader_ = read_leader_info(reader.getLeaderInfo());
  }
}

/*
 * Client Request Call
 */
void craft::ClientRequestCall::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initClientRequestCall();
  builder.setSource(id_reader(id_));
  builder.setStateId(state_id_reader(state_id_));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
  builder.setProximateServer(id_reader(proximate_server_));
  builder.setBroadcast(broadcast_);
  builder.setLastHandledResultOffset(
    rpc_id_.seqno().get() - last_handled_result_.get());
  builder.setLastCommittedIndex(last_committed_index_.get());
  builder.setRequest(data_reader(request_));
}

void craft::ClientRequestCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getClientRequestCall();
  id_ = craft::read_id(reader.getSource());
  state_id_ = craft::read_state_id(reader.getStateId());
  rpc_id_ = RpcId { id_, reader.getRpcSeqno() };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  proximate_server_ = craft::read_id(reader.getProximateServer());
  broadcast_ = reader.getBroadcast();
  last_handled_result_ = rpc_id_.seqno() - reader.getLastHandledResultOffset();
  last_committed_index_ = craft::Index { reader.getLastCommittedIndex() };
  request_ = craft::read_data(reader.getRequest());
}

/*
 * Client Request Result
 */
void craft::ClientRequestResult::do_write_capnp(
  craftp::Rpc::Builder& root) const
{
  auto builder = root.initClientRequestResult();
  builder.setSource(id_reader(id_));
  builder.setRpcSource(id_reader(rpc_id_.id()));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
  builder.setErrorCode(craftp::ClientRequestResult::ErrorCode(ec_));
  if (ec_ == error_code::not_a_leader) {
    auto leader_builder = builder.getLeaderInfo();
    write_leader_info(leader_, leader_builder);
  }
}

void craft::ClientRequestResult::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getClientRequestResult();
  id_ = read_id(reader.getSource());
  rpc_id_
    = RpcId { craft::read_id(reader.getRpcSource()), reader.getRpcSeqno() };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  ec_ = error_code(reader.getErrorCode());
  if (reader.hasLeaderInfo()) {
    leader_ = read_leader_info(reader.getLeaderInfo());
  }
}

craft::ClientConfigCall::ClientConfigCall()
  : ClientRpc { Rpc::client_config_call }
  , state_id_ {}
  , proximate_server_ {}
  , last_handled_result_ {}
  , context_ {}
{
}

craft::ClientConfigCall::ClientConfigCall(const ClientCallParams& params)
  : ClientRpc { Rpc::client_config_call, params }
  , state_id_ { params.state_id }
  , proximate_server_ { params.proximate_server }
  , last_handled_result_ { params.last_handled_result }
  , context_ {}
{
}

void craft::ClientConfigCall::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initClientConfigCall();
  builder.setSource(id_reader(id_));
  builder.setStateId(state_id_reader(state_id_));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
  builder.setProximateServer(id_reader(proximate_server_));
  builder.setLastHandledResultOffset(
    rpc_id_.seqno().get() - last_handled_result_.get());
  context_->write_capnp(builder);
}

void craft::ClientConfigCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getClientConfigCall();
  id_ = read_id(reader.getSource());
  state_id_ = read_state_id(reader.getStateId());
  rpc_id_ = RpcId{id_, reader.getRpcSeqno()};
  incarnation_ = IncarnationId{reader.getIncarnation()};
  proximate_server_ = read_id(reader.getProximateServer());
  last_handled_result_ = rpc_id_.seqno() - reader.getLastHandledResultOffset();
  switch (reader.which()) {
  case craftp::ClientConfigCall::Which::DESYNC:
    context_.reset(new DesyncContext);
    break;
  case craftp::ClientConfigCall::Which::RESYNC:
    context_.reset(new ResyncContext);
    break;
  }
  if (! context_) {
    std::ostringstream os;
    os << "Unknown ClientConfigCall: " << reader.which();
    throw InvalidArgument(os.str());
  }
  context_->read_capnp(reader);
}

void craft::ClientConfigCall::DesyncContext::write_capnp(
  craftp::ClientConfigCall::Builder& builder) const
{
  builder.initDesync();
}

void craft::ClientConfigCall::DesyncContext::handle(Handler& handler)
{
  handler.handle_desync();
}

std::shared_ptr<const craft::ClientConfigCall>
craft::ClientConfigCall::make_desync(const ClientCallParams& params)
{
  auto ret = std::make_shared<ClientConfigCall>(params);
  ret->context_.reset(new DesyncContext{});
  return ret;
}

void craft::ClientConfigCall::ResyncContext::write_capnp(
  craftp::ClientConfigCall::Builder& builder) const
{
  builder.initResync();
}

void craft::ClientConfigCall::ResyncContext::handle(Handler& handler)
{
  handler.handle_resync();
}

std::shared_ptr<const craft::ClientConfigCall>
craft::ClientConfigCall::make_resync(const ClientCallParams& params)
{
  auto ret = std::make_shared<ClientConfigCall>(params);
  ret->context_.reset(new ResyncContext{});
  return ret;
}

craft::ClientConfigResult::ClientConfigResult()
  : ClientRpc { Rpc::client_config_result }
{
}

craft::ClientConfigResult::ClientConfigResult(
  const ClientResultParams& params, ErrorCode ec)
  : ClientRpc { Rpc::client_config_result, params }
  , error_code_ { ec }
  , current_leader_ { params.current_leader }
{
}

void craft::ClientConfigResult::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initClientConfigResult();
  builder.setSource(id_reader(id_));
  builder.setRpcSource(id_reader(rpc_id_.id()));
  builder.setRpcSeqno(rpc_id_.seqno().get());
  builder.setIncarnation(incarnation_.get());
  builder.setErrorCode(craftp::ClientConfigResult::ErrorCode(error_code_));
  if (error_code_ == ErrorCode::not_a_leader) {
    auto leader_builder = builder.getLeaderInfo();
    write_leader_info(current_leader_, leader_builder);
  }
}

void craft::ClientConfigResult::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getClientConfigResult();
  id_ = read_id(reader.getSource());
  rpc_id_
    = RpcId { craft::read_id(reader.getRpcSource()), reader.getRpcSeqno() };
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  error_code_ = ErrorCode(reader.getErrorCode());
  if (reader.hasLeaderInfo()) {
    current_leader_ = read_leader_info(reader.getLeaderInfo());
  }
}

std::shared_ptr<const craft::ClientRequestResult>
craft::make_result(const craft::Id& target,
                   const craft::RequestEvent& event)
{
  if (event.cert_result() == craft::Certifier::success) {
    // Passed certification
    return craft::pool_alloc<craft::ClientRequestResult>::allocate_shared(
      target, event.rpc_id(), event.incarnation(),
      craft::ClientRequestResult::success);
  } else {
    return craft::pool_alloc<craft::ClientRequestResult>::allocate_shared(
      target, event.rpc_id(), event.incarnation(), event.cert_result(),
      craft::ClientRequestResult::cert_failed, event.cert_meta());
  }
}

void craft::ClientFeedbackCall::do_write_capnp(craftp::Rpc::Builder& root) const
{
  auto builder = root.initClientFeedbackCall();
  builder.setSource(id_reader(id_));
  builder.setIncarnation(incarnation_.get());
  builder.setStateId(state_id_reader(state_id_));
  builder.setLastCommitted(last_committed_.get());
}

void craft::ClientFeedbackCall::do_read_capnp(craftp::Rpc::Reader& root)
{
  auto reader = root.getClientFeedbackCall();
  id_ = read_id(reader.getSource());
  incarnation_ = craft::IncarnationId { reader.getIncarnation() };
  state_id_ = read_state_id(reader.getStateId());
  last_committed_ = craft::Index { reader.getLastCommitted() };
}
