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
#include "craft/logger.hpp"
#include "craft/rpc_id.hpp"
#include "runtime_assert.hpp"

#include "craft/pool_alloc.hpp"

#include <sstream>

// Visitors to inspect RPC result. Will record accept = true if the
// result should be processed by the pipeline.
struct craft::Client::inspect : public craft::RpcVisitor {
  using RpcVisitor::visit;

  inspect(Client& client)
    : client_(client)
  {
  }

  template <class RPC> int inspect_incarnation(const RPC& rpc)
  {
    if (client_.persistent_state_.incarnation() != rpc->incarnation()) {
      accept = false;
      return 1;
    }
    return 0;
  }

  void visit(const std::shared_ptr<const RegisterClientResult>& rcr) override
  {
    if (inspect_incarnation(rcr))
      return;

    switch (rcr->ec()) {
    case RegisterClientResult::success:
      accept = true;
      break;
    default:
      accept = false;
      break;
    }
  }

  void visit(const std::shared_ptr<const ClientRequestResult>& crr) override
  {
    if (inspect_incarnation(crr))
      return;

    switch (crr->ec()) {
    case ClientRequestResult::success:
    case ClientRequestResult::cert_failed:
      accept = true;
      break;
    case ClientRequestResult::invalid_rpc_id:
      HANDLER_LOG_DEBUG_F(client_, "client_rpc_error")
        << "Got invalid RPC id response from leader to "
        << crr->rpc_id().seqno() << " last valid seqno "
        << crr->last_valid_rpc_id().seqno() << " pipeline head at "
        << client_.pipeline_.head_seqno()
        << ", waiting for leader tracker timer to expire";
      // Don't attempt to restart pipeline here. It will lead to
      // flooding the network with deep pipeline. Signal pipeline
      // instead that it will be restarted soon and should not
      // send new calls.
      client_.pipeline_.restarting();
      accept = false;
      break;
    default:
      accept = false;
      break;
    }
  }

  void visit(const std::shared_ptr<const DeregisterClientResult>& urc) override
  {
    if (inspect_incarnation(urc))
      return;

    switch (urc->ec()) {
    case DeregisterClientResult::success:
      accept = true;
      break;
    default:
      accept = false;
      break;
    }
  }

  void visit(const std::shared_ptr<const ClientConfigResult>& result) override
  {
    if (inspect_incarnation(result)) {
      return;
    }
    switch (result->error_code()) {
    case ClientConfigResult::success:
      accept = true;
      break;
    default:
      accept = false;
      break;
    }
  }

  Client& client_;
  bool accept { false };
};

craft::Client::Client(IoService& io_service, const Id& id,
  const StateId& state_id, const std::shared_ptr<LeaderTracker>& leader_tracker,
  PersistentStore& state_store, const Params& params)
  : IoServiceHandler(io_service, id, "client")
  , io_service_(io_service)
  , state_store_ { state_store }
  , persistent_state_(state_store_, "client")
  , state_id_(state_id)
  , session_token_()
  , connection_state_(s_closed)
  , leader_tracker_(leader_tracker)
  , inspect_(std::make_unique<inspect>(*this))
  , pipeline_()
  , pipeline_call_handler_([this](const std::shared_ptr<const Rpc>& rpc, bool is_retrans) {
    if (leader_tracker_->current_leader().id().is_nil())
      return;

    try {
      HANDLER_LOG_DEBUG_F(*this, "client_rpc")
        << "send one: is_retrans " << is_retrans <<" rpc " << *rpc;
      if (rpc->type() == Rpc::client_request_call) {
        auto& call = rpc->cast_to<ClientRequestCall>();

        IoService::broadcast_group broadcast_group{};
        /* Retransmissions are unicast to assumed Leader to trigger leader
         * detection. This makes Followers/Candidates to respond with
         * not_a_leader error with leader info. */
        if (is_retrans) {
          call.set_broadcast(false);
        } else {
          broadcast_group = leader_tracker_->broadcast_group(proximate_server_);
          call.set_broadcast(!broadcast_group.empty());
        }
        if (!broadcast_group.empty()) {
          io_service_.broadcast(rpc, broadcast_group);
          HANDLER_LOG_DEBUG_F(*this, "client_rpc")
            << "Broadcasting to " << broadcast_group.size();
        } else {
          assert(!call.broadcast());
          HANDLER_LOG_DEBUG_F(*this, "client_rpc")
            << "No broadcast group, sending unicast to leader "
            << leader_tracker_->current_leader().id() << " retrans "
            << is_retrans;
          io_service_.send(rpc, leader_tracker_->current_leader().id());
        }
      } else {
        io_service_.send(rpc, leader_tracker_->current_leader().id());
      }
      leader_tracker_->reset_timer(this);
    } catch (const NotConnectedError&) {
      HANDLER_LOG_DEBUG_F(*this, "client_rpc")
        << "Error while sending, not connected";
    } catch (const NoBufferSpaceError&) {
      log_info(*this) << "No buffer space";
    } catch (const std::exception& e) {
      log_info(*this) << "Error while sending " << e.what();
    }
  })
  , pipeline_result_handler_([this](const std::shared_ptr<const Rpc>& result) {
    result->accept(*this);
  })
  , handler_()
  , results_(ClientRequestResult::cert_failed + 1)
  , proximate_server_()
  , last_handled_result_()
  , connection_handler_(std::make_shared<connection_handler>(*this))
  , result_handlers_()
  , stats_()
{
  pipeline_.max_depth(params.max_pipeline_depth);
  leader_tracker_->register_handler(this);
  io_service_.register_handler(connection_handler_);

  auto fn = [this](const std::shared_ptr<const Rpc>& rpc) {
    rpc->accept(*inspect_);
    if (inspect_->accept) {
      pipeline_.result(rpc, pipeline_call_handler_, pipeline_result_handler_);
      cancel_timers_if_pipeline_empty();
    }
  };

  io_service_.register_handler(self(), craft::Rpc::register_client_result, fn);
  io_service_.register_handler(
    self(), craft::Rpc::unregister_client_result, fn);
  io_service_.register_handler(self(), craft::Rpc::client_request_result, fn);
  io_service_.register_handler(self(), craft::Rpc::client_config_result, fn);
  io_service_.register_target(self(), "client");
}

craft::Client::~Client()
{
  io_service_.unregister_handler(connection_handler_);
  io_service_.deregister_handler(self(), craft::Rpc::register_client_result);
  io_service_.deregister_handler(self(), craft::Rpc::unregister_client_result);
  io_service_.deregister_handler(self(), craft::Rpc::client_request_result);
  io_service_.deregister_handler(self(), craft::Rpc::client_config_result);
  io_service_.deregister_target(self(), "client");
  leader_tracker_->deregister_handler(this);
  HANDLER_LOG_DEBUG_F(*this, "client_dtor") << "request results:";
  for (size_t i(0); i < results_.size(); ++i) {
    HANDLER_LOG_DEBUG_F(*this, "client_dtor")
      << "type: " << i << ": " << results_[i];
  }
}

void craft::Client::recover()
{
  try {
    persistent_state_.read();
    if (persistent_state_.id() != self()) {
      std::ostringstream oss;
      oss << "Id found from the state file " << persistent_state_.id()
          << " does not match configured id " << self()
          << ". To continue the file " << state_store_.filename()
          << " must be removed.";
      throw RuntimeError(oss.str());
    }
  } catch (const FileNotFound& e) {
    log_info(*this) << "State not recovered from persistent store, "
                    << "assuming clean start";
  }
}

void craft::Client::close()
{
  connection_state_ = s_closed;
  pipeline_ = RpcPipeline();
  last_handled_result_ = 0;
}

void craft::Client::destroy()
{
  state_store_.destroy();
}

void craft::Client::register_client(result_handler_type result_handler,
                                    const SessionParams& session_params)
{
  runtime_assert(connection_state_ == s_closed);
  persistent_state_.write(self(), persistent_state_.incarnation() + 1);
  session_token_ = 0;

  HANDLER_LOG_DEBUG_F(*this, "client")
    << "registering client " << self() << " incarnation "
    << persistent_state_.incarnation();

  leader_tracker_->reset_timer(this);
  proximate_server_ = session_params.proximate_server;

  auto call = std::make_shared<RegisterClientCall>(self(), state_id_,
    persistent_state_.incarnation(),
    ClientInfo(self(), persistent_state_.incarnation(), state_id_, 0,
      session_params.session_timeout, session_params.app_meta,
      session_params.capabilities));
  pipeline_.call(call, 1, pipeline_call_handler_);
  connection_state_ = s_registering;

  if (result_handler) {
    result_handlers_.insert(
      std::make_pair(call->rpc_id().seqno(), result_handler));
  }
}

void craft::Client::unregister_client(result_handler_type result_handler)
{
  HANDLER_LOG_DEBUG_F(*this, "client") << "unregistering client " << self();
  if (connection_state_ == s_closed) {
    return;
  }
  runtime_assert(pipeline_.next_seqno() > 0);
  RpcId rpc_id(self(), pipeline_.next_seqno());
  pipeline_.call(std::make_shared<DeregisterClientCall>(ClientCallParams{self(), state_id_, rpc_id,
    persistent_state_.incarnation(), proximate_server_, last_handled_result_}),
    1, pipeline_call_handler_);
  connection_state_ = s_unregistering;
  if (result_handler) {
    result_handlers_.insert(std::make_pair(rpc_id.seqno(), result_handler));
  }
}

void craft::Client::on_leader_change()
{
  if (pipeline_.size()) {
    pipeline_.restart([this](const auto& rpc, bool is_retrans) {
      assert(is_retrans);
      HANDLER_LOG_DEBUG_F(*this, "client_pipeline")
        << "Pipeline restarted at " << pipeline_.head_seqno()
        << " sending first: " << rpc->rpc_id();
      pipeline_call_handler_(rpc, is_retrans);
    });
    leader_tracker_->reset_timer(this);
  }
}

void craft::Client::send_feedback(Index last_committed)
{
  if (connection_state_ != s_registered
      || leader_tracker_->current_leader().id().is_nil()) {
    return;
  }

  try {
    auto rpc = std::make_shared<ClientFeedbackCall>(self(), incarnation(), state_id_, last_committed);
    io_service_.send(rpc, leader_tracker_->current_leader().id());
  } catch (const NotConnectedError&) {
    HANDLER_LOG_DEBUG_F(*this, "client_rpc")
        << "Error while sending, not connected";
  } catch (const NoBufferSpaceError&) {
    log_info(*this) << "No buffer space";
  } catch (const std::exception& e) {
    log_info(*this) << "Error while sending " << e.what();
  }
}

void craft::Client::on_rpc(const RegisterClientResult& rcr)
{
  HANDLER_LOG_DEBUG_F(*this, "rcr_recv") << rcr;
  switch (rcr.ec()) {
  case RegisterClientResult::success:
    session_token_ = rcr.session_token();
    invoke_result_handler(rcr.rpc_id().seqno(), result_status::success);
    if (handler_)
      handler_->on_client_connect(ServiceList());
    if (connection_state_ != s_unregistering) {
      connection_state_ = s_registered;
      HANDLER_LOG_DEBUG_F(*this, "client") << "registered";
    }
    else {
      HANDLER_LOG_DEBUG_F(*this, "client") << "not registered";
    }
    break;
  default:
    log_error(*this) << "Unknown error code: " << rcr;
    throw NotImplementedError();
    break;
  }
}

void craft::Client::on_rpc(const DeregisterClientResult& ucr)
{
  runtime_assert(connection_state_ == s_unregistering);
  switch (ucr.ec()) {
  case DeregisterClientResult::success: {
    HANDLER_LOG_DEBUG_F(*this, "client") << "unregistered";
    connection_state_ = s_closed;
    invoke_result_handler(ucr.rpc_id().seqno(), result_status::success);
    assert(result_handlers_.empty());
    if (handler_)
      handler_->on_client_disconnect();
    break;
  }
  default:
    throw NotImplementedError();
    break;
  }
}

void craft::Client::on_rpc(const ClientRequestResult& crr,
  const std::shared_ptr<const ClientRequestResult>&)
{
  HANDLER_LOG_DEBUG_F(*this, "crr_recv") << crr;
  runtime_assert(handler_ != nullptr);
  ++results_[crr.ec()];

  switch (crr.ec()) {
  case ClientRequestResult::success:
  case ClientRequestResult::cert_failed: {
    HANDLER_LOG_DEBUG_F(*this, "crr_recv")
      << "Client request " << crr.rpc_id() << " result " << crr.ec();
    if (handler_) {
      handler_->on_result(crr.rpc_id(),
        crr.ec() == ClientRequestResult::success ? ClientHandler::success
                                                 : ClientHandler::cert_failed,
        crr.cert_meta());
      last_handled_result_ = crr.rpc_id().seqno();
    }
    break;
  }
  default:
    throw NotImplementedError();
  }
}

void craft::Client::on_rpc(const ClientConfigResult& result)
{
  HANDLER_LOG_DEBUG_F(*this, "ccr_recv") << result;
  switch (result.error_code()) {
    case ClientConfigResult::success:
      if (handler_) {
        handler_->on_result(result.rpc_id(),
                            ClientHandler::success, Buffer{});
      }
      break;
  default:
    throw NotImplementedError();
    break;
  }
}

const char* craft::Client::connection_state_str() const
{
  switch(connection_state_)
  {
    case s_closed:
      return "closed";
    case s_registering:
      return "registering";
    case s_registered:
      return "registered";
    case s_unregistering:
      return "unregistering";
  }
  assert(0);
  return "unknown";
}

void craft::Client::cancel_timers_if_pipeline_empty()
{
  if (pipeline_.size() == 0) {
    leader_tracker_->cancel_timer(this);
  }
}

void craft::Client::register_handler(ClientHandler* handler)
{
  assert(handler_ == nullptr);
  handler_ = handler;
}

void craft::Client::unregister_handler(ClientHandler* handler)
{
  assert(handler_ == handler);
  (void)handler;
  handler_ = nullptr;
}

craft::RpcId craft::Client::request(const ConstBuffer& buffer,
  Index last_committed_index)
{
  if (connection_state_ != s_registered) {
    craft::log_info() << "Client::request() connection state not registered: "
                      << connection_state_str();
    return {};
  }
  if (buffer.size() + message_framing_reserve_bytes > max_message_payload_bytes) {
    craft::log_warning() << "Client::request() rejecting oversized payload: "
                         << buffer.size() << " bytes exceeds max "
                         << max_message_payload_bytes << " - "
                         << message_framing_reserve_bytes << " reserve";
    return {};
  }
  // Allocate a new RPC id
  RpcId rpc_id(self(), pipeline_.next_seqno());
  auto crc(craft::pool_alloc<ClientRequestCall>::allocate_shared(self(),
    state_id_, rpc_id, persistent_state_.incarnation(), proximate_server_,
    last_handled_result_, buffer, last_committed_index));
  pipeline_.call(crc, crc->request().size(), pipeline_call_handler_);
  stats_.bytes_sent += crc->request().size();
  ++stats_.requests_sent;
  return rpc_id;
}

craft::RpcId craft::Client::read_request(const ConstBuffer& buffer,
  Index last_committed_index)
{
  if (connection_state_ != s_registered) {
    craft::log_info()
      << "Client::read_request() connection state not registered: "
      << connection_state_str();
    return {};
  }
  if (buffer.size() + message_framing_reserve_bytes > max_message_payload_bytes) {
    craft::log_warning()
      << "Client::read_request() rejecting oversized payload: "
      << buffer.size() << " bytes exceeds max "
      << max_message_payload_bytes << " - "
      << message_framing_reserve_bytes << " reserve";
    return {};
  }
  RpcId rpc_id(self(), pipeline_.next_seqno());
  auto crc(craft::pool_alloc<ClientRequestCall>::allocate_shared(self(),
    state_id_, rpc_id, persistent_state_.incarnation(), proximate_server_,
    last_handled_result_, buffer, last_committed_index));
  pipeline_.call(crc, crc->request().size(), pipeline_call_handler_);
  stats_.bytes_sent += crc->request().size();
  ++stats_.read_requests_sent;
  return rpc_id;
}

void
craft::Client::deliver_result(const craft::Id& target,
                              const craft::RequestEvent& event)
{
  const auto& crr = make_result(target, event);
  crr->accept(*inspect_);
  if (inspect_->accept) {
    pipeline_.result(crr, pipeline_call_handler_, pipeline_result_handler_);
    cancel_timers_if_pipeline_empty();
  }
}

craft::RpcId craft::Client::desync()
{
  craft::log_info() << "Client " << self() << " desyncing";
  if (connection_state_ != s_registered) {
    craft::log_info() << "Client::desync() connection state not registered: "
                      << connection_state_str();
    return {};
  }
  RpcId rpc_id { self(), pipeline_.next_seqno() };
  auto call = ClientConfigCall::make_desync(ClientCallParams{self(), state_id_, rpc_id,
    persistent_state_.incarnation(), proximate_server_, last_handled_result_});
  pipeline_.call(call, 0, pipeline_call_handler_);
  return rpc_id;
}

craft::RpcId craft::Client::resync()
{
  craft::log_info() << "Client " << self() << " resyncing";
  if (connection_state_ != s_registered) {
    craft::log_info() << "Client::resync() connection state not registered: "
                      << connection_state_str();
    return {};
  }
  RpcId rpc_id { self(), pipeline_.next_seqno() };
  auto call = ClientConfigCall::make_resync(ClientCallParams { self(), state_id_, rpc_id,
    persistent_state_.incarnation(), proximate_server_, last_handled_result_ });
  pipeline_.call(call, 0, pipeline_call_handler_);
  return rpc_id;
}

void craft::Client::connection_handler::on_connect(
  const ServiceList& /* service_list */)
{
}

void craft::Client::connection_handler::on_disconnect(const ServiceList&) { }

craft::IncarnationId craft::Client::incarnation() const
{
  return persistent_state_.incarnation();
}

craft::Ptree craft::Client::as_ptree() const
{
  Ptree ret;
  ret.put("id", self().to_string());
  ret.put("incarnation", persistent_state_.incarnation().to_string());
  ret.put("connection_state", connection_state_str());
  ret.put("session_token", session_token_.get());
  ret.put("last_handled_result", last_handled_result_.get());
  ret.put("proximate_server", proximate_server_.to_string());
  ret.put("pipeline_bytes_sent", stats_.bytes_sent);
  ret.put("pipeline_requests_sent", stats_.requests_sent);
  ret.put("pipeline_read_requests_sent", stats_.read_requests_sent);
  ret.put("pipeline_depth", pipeline_.depth());
  ret.put("pipeline_size", pipeline_.size());
  ret.put("pipeline_waiting_send", pipeline_.waiting_send());
  ret.put("pipeline_waiting_result", pipeline_.waiting_result());
  ret.put("pipeline_next_seqno", pipeline_.next_seqno());
  ret.put("pipeline_head_seqno", pipeline_.head_seqno());
  ret.put("result_handlers_pending", result_handlers_.size());
  return ret;
}
