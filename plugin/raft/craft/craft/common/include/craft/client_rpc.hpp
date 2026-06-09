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

/** @file client_rpc.hpp
 *
 * Client RPC messages.
 *
 * Client registration must be done using register_client RPC before
 * sending requests to leader.
 *
 * Leader will expect periodic client_request_calls from the client,
 * otherwise the client session will expire eventually. If the client
 * is expected to remain idle for long periods of time, it should
 * send dummy heartbeat or read requests periodically to keep the session
 * alive.
 *
 * When client is shut down it should unregister itself using
 * unregister_client RPC. If the client fails to unregister itself
 * and restarts with the same client id it will receive already
 * registered error when trying to register. In order to restart
 * Client, the recover() method must be called to start in
 * new incarnation.
 */

#pragma once
#ifndef CRAFT_CLIENT_RPC_HPP
#define CRAFT_CLIENT_RPC_HPP

#include "craft/client_info.hpp"
#include "craft/io_service.hpp"
#include "craft/leader_info.hpp"
#include "craft/rpc.hpp"
#include "craft/rpc_visitor.hpp"

#include "craft/event.hpp"
#include "craft/certifier.hpp"
#include "craft/const_buffer.hpp"

#include "protocol.capnp.h"

#include <memory>

namespace craft {
/** Mandatory parameters for all Client call messages. */
struct ClientCallParams {
  Id source;                    /** Source of the message. */
  StateId state_id;             /** State identifier. */
  RpcId rpc_id;                 /** Unique RpcId for the call. */
  IncarnationId incarnation;    /** Client incarnation. */
  Id proximate_server;          /** Server instance closes to the Client. */
  RpcSeqno last_handled_result; /** The RcpSeqno of the last result Client has
                                   handled. */
};

/** Mandatory parameters for all Client result messages. */
struct ClientResultParams {
  Id source;                 /** Source of the message. */
  RpcId rpc_id;              /** RpcId matching to call. */
  IncarnationId incarnation; /** Client incarnation. */
  LeaderInfo current_leader; /** Leader info for not-a-leader results. */
};

// Base class for all client RPC messages
class ClientRpc : public Rpc {
public:
  ClientRpc(Rpc::type_id type)
    : Rpc(type)
    , incarnation_()
  {
  }
  ClientRpc(Rpc::type_id type, const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation)
    : Rpc(type, id, rpc_id)
    , incarnation_(incarnation)
  {
  }
  ClientRpc(Rpc::type_id type, const ClientCallParams& params)
    : Rpc { type, params.source, params.rpc_id }
    , incarnation_ { params.incarnation }
  {
  }
  ClientRpc(Rpc::type_id type, const ClientResultParams& params)
    : Rpc { type, params.source, params.rpc_id }
    , incarnation_ { params.incarnation }
  {
  }
  IncarnationId incarnation() const { return incarnation_; }

protected:
  IncarnationId incarnation_;
};

class RegisterClientCall
  : public ClientRpc,
    public std::enable_shared_from_this<RegisterClientCall> {
public:
  RegisterClientCall()
    : ClientRpc(Rpc::register_client_call)
    , state_id_()
    , info_()
  {
  }
  RegisterClientCall(const Id& id, const StateId& state_id,
    IncarnationId incarnation, const ClientInfo& info)
    : ClientRpc(Rpc::register_client_call, id, RpcId(id, 0), incarnation)
    , state_id_(state_id)
    , info_(info)
  {
  }
  const ClientInfo& client_info() const { return info_; }
  const StateId& state_id() const { return state_id_; }

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  const ClientInfo& info() const { return info_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  StateId state_id_;
  ClientInfo info_;
};

class RegisterClientResult
  : public ClientRpc,
    public std::enable_shared_from_this<RegisterClientResult> {
public:
  enum error_code : uint16_t {
    success = uint16_t(craftp::RegisterClientResult::ErrorCode::SUCCESS),
    not_a_leader
    = uint16_t(craftp::RegisterClientResult::ErrorCode::NOT_A_LEADER),
    already_registered
    = uint16_t(craftp::RegisterClientResult::ErrorCode::ALREADY_REGISTERED)
  };

  RegisterClientResult()
    : ClientRpc(Rpc::register_client_result)
    , session_token_()
    , ec_()
    , leader_()
  {
  }

  RegisterClientResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, Index session_token,
    RegisterClientResult::error_code ec)
    : ClientRpc(Rpc::register_client_result, id, rpc_id, incarnation)
    , session_token_(session_token)
    , ec_(ec)
    , leader_()
  {
    assert(ec_ == success || ec_ == already_registered);
  }

  RegisterClientResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, RegisterClientResult::error_code ec,
    const LeaderInfo& leader)
    : ClientRpc(Rpc::register_client_result, id, rpc_id, incarnation)
    , session_token_()
    , ec_(ec)
    , leader_(leader)
  {
    assert(ec_ == not_a_leader);
  }

  static std::shared_ptr<RegisterClientResult> make_already_registered(
    const RegisterClientCall&, const Id& source_id);

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

  Index session_token() const { return session_token_; }
  RegisterClientResult::error_code ec() const { return ec_; }
  const LeaderInfo& leader() const { return leader_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  Index session_token_;
  RegisterClientResult::error_code ec_;
  LeaderInfo leader_;
};

class DeregisterClientCall
  : public ClientRpc,
    public std::enable_shared_from_this<DeregisterClientCall> {
public:
  DeregisterClientCall()
    : ClientRpc(Rpc::unregister_client_call)
    , state_id_()
  {
  }

  DeregisterClientCall(const ClientCallParams& params)
    : ClientRpc(Rpc::unregister_client_call, params)
    , state_id_(params.state_id)
  {
  }

  const StateId& state_id() const { return state_id_; }

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  StateId state_id_;
};

class DeregisterClientResult
  : public ClientRpc,
    public std::enable_shared_from_this<DeregisterClientResult> {
public:
  enum error_code : uint16_t {
    success = uint16_t(craftp::DeregisterClientResult::ErrorCode::SUCCESS),
    not_a_leader = uint16_t(craftp::DeregisterClientResult::ErrorCode::NOT_A_LEADER),
    not_registered = uint16_t(craftp::DeregisterClientResult::ErrorCode::NOT_REGISTERED)
  };

  DeregisterClientResult()
    : ClientRpc(Rpc::unregister_client_result)
    , ec_()
    , leader_()
  {
  }

  DeregisterClientResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, DeregisterClientResult::error_code ec)
    : ClientRpc(Rpc::unregister_client_result, id, rpc_id, incarnation)
    , ec_(ec)
    , leader_()
  {
    assert(ec_ == success || ec_ == not_registered);
  }

  DeregisterClientResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, DeregisterClientResult::error_code ec,
    const LeaderInfo& leader)
    : ClientRpc(Rpc::unregister_client_result, id, rpc_id, incarnation)
    , ec_(ec)
    , leader_(leader)
  {
    assert(ec_ == not_a_leader);
  }

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  DeregisterClientResult::error_code ec() const { return ec_; }
  const LeaderInfo& leader() const { return leader_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  DeregisterClientResult::error_code ec_;
  LeaderInfo leader_;
};

class ClientRequestCall
  : public ClientRpc,
    public std::enable_shared_from_this<ClientRequestCall> {
public:
  ClientRequestCall()
    : ClientRpc(Rpc::client_request_call)
    , state_id_()
    , proximate_server_()
    , broadcast_ { false }
    , last_handled_result_()
    , last_committed_index_()
    , request_()
  {
  }

  ClientRequestCall(const Id& id, const StateId& state_id, const RpcId& rpc_id,
    IncarnationId incarnation, const Id& proximate_server,
    RpcSeqno last_handled_result, const ConstBuffer& request,
    Index last_committed_index)
    : ClientRpc { Rpc::client_request_call, id, rpc_id, incarnation }
    , state_id_(state_id)
    , proximate_server_ { proximate_server }
    , broadcast_ { false }
    , last_handled_result_ { last_handled_result }
    , last_committed_index_ { last_committed_index }
    , request_ { request }
  {
  }
  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  const StateId& state_id() const { return state_id_; }
  const Id& proximate_server() const { return proximate_server_; }
  void set_broadcast(bool broadcast) const { broadcast_ = broadcast; }
  bool broadcast() const { return broadcast_; }
  RpcSeqno last_handled_result() const { return last_handled_result_; }
  Index last_committed_index() const { return last_committed_index_; }
  ConstBuffer request() const { return request_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  StateId state_id_;
  // Server which is know to be closest to the client.
  // Nil if unknown.
  Id proximate_server_;
  /* True if the call is broadcasted to all servers in the cluster.
   * This is mutable because the value cannot be known at construction
   * time and it is changed later when the call is processed from the
   * pipeline. */
  mutable bool broadcast_;
  // RPC sequence number of last handled result by the client.
  // This is used to purge result cache on server.
  RpcSeqno last_handled_result_;
  // Last index the client application has committed. If non-zero, the
  // leader uses this to update flow control state for this client.
  Index last_committed_index_;
  Buffer request_;
};

class ClientRequestResult
  : public ClientRpc,
    public std::enable_shared_from_this<ClientRequestResult> {
public:
  enum error_code : uint16_t {
    success
    = uint16_t(craftp::ClientRequestResult::ErrorCode::SUCCESS),
    not_registered
    = uint16_t(craftp::ClientRequestResult::ErrorCode::NOT_REGISTERED),
    not_a_leader
    = uint16_t(craftp::ClientRequestResult::ErrorCode::NOT_A_LEADER),
    invalid_rpc_id
    = uint16_t(craftp::ClientRequestResult::ErrorCode::INVALID_RPC_ID),
    cert_failed
    = uint16_t(craftp::ClientRequestResult::ErrorCode::CERT_FAILED),
    invalid_state_id = uint16_t(craftp::ClientRequestResult::ErrorCode::INVALID_STATE_ID)
  };

  ClientRequestResult()
    : ClientRpc(Rpc::client_request_result)
    , leader_()
    , last_valid_rpc_id_()
    , cert_result_()
    , ec_()
    , cert_meta_()
  {
  }

  // Success or not registered
  ClientRequestResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, enum error_code ec)
    : ClientRpc(Rpc::client_request_result, id, rpc_id, incarnation)
    , leader_()
    , last_valid_rpc_id_()
    , cert_result_()
    , ec_(ec)
    , cert_meta_()
  {
    assert(ec_ == success || ec_ == not_registered || ec_ == invalid_state_id);
  }

  // not_a_leader
  ClientRequestResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, const LeaderInfo& leader, enum error_code ec)
    : ClientRpc(Rpc::client_request_result, id, rpc_id, incarnation)
    , leader_(leader)
    , last_valid_rpc_id_()
    , cert_result_()
    , ec_(ec)
    , cert_meta_()
  {
    assert(ec_ == not_a_leader);
  }

  // invalid_rpc_id
  ClientRequestResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, const RpcId& last_valid_rpc_id,
    enum error_code ec)
    : ClientRpc(Rpc::client_request_result, id, rpc_id, incarnation)
    , leader_()
    , last_valid_rpc_id_(last_valid_rpc_id)
    , cert_result_()
    , ec_(ec)
    , cert_meta_()
  {
    assert(ec_ == invalid_rpc_id);
  }

  // cert_failed
  ClientRequestResult(const Id& id, const RpcId& rpc_id,
    IncarnationId incarnation, Certifier::result cert_result,
    enum error_code ec, const Buffer& cert_meta)
    : ClientRpc(Rpc::client_request_result, id, rpc_id, incarnation)
    , leader_()
    , last_valid_rpc_id_()
    , cert_result_(cert_result)
    , ec_(ec)
    , cert_meta_(cert_meta)
  {
    assert(ec_ == cert_failed);
  }

  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }

  const LeaderInfo& leader() const { return leader_; }

  const RpcId& last_valid_rpc_id() const { return last_valid_rpc_id_; }

  Certifier::result cert_result() const { return cert_result_; }

  enum error_code ec() const { return ec_; }

  const Buffer& cert_meta() const { return cert_meta_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  LeaderInfo leader_;
  RpcId last_valid_rpc_id_;
  Certifier::result cert_result_;
  enum error_code ec_;
  Buffer cert_meta_;
};

/**
   A class representing Client configuration call.
*/
class ClientConfigCall : public ClientRpc,
                         public std::enable_shared_from_this<ClientConfigCall> {
public:
  /** Default constructor. Constructs a stateless ClientConfigCall. */
  ClientConfigCall();
  /** Construct a ClientConfigCall.
   * @param params ClientCallParams.
   */
  ClientConfigCall(const ClientCallParams& params);
  const StateId& state_id() const { return state_id_; }
  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  /** Make desync call.
   * @param params ClientCallParams.
   */
  static std::shared_ptr<const ClientConfigCall> make_desync(
    const ClientCallParams& params);

  /** Make resync call.
   * @param params ClientCallParams.
   */
  static std::shared_ptr<const ClientConfigCall> make_resync(
    const ClientCallParams& params);

  const Id& proximate_server() const { return proximate_server_; }
  RpcSeqno last_handled_result() const { return last_handled_result_; }

  struct Handler {
    virtual ~Handler() = default;
    virtual void handle_desync() = 0;
    virtual void handle_resync() = 0;
  };

  void handle(Handler& handler) const { context_->handle(handler); }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  struct Context {
    virtual ~Context() = default;
    virtual void write_capnp(craftp::ClientConfigCall::Builder&) const = 0;
    virtual void read_capnp(craftp::ClientConfigCall::Reader&) = 0;
    virtual void handle(Handler&) = 0;
  };
  struct DesyncContext : Context {
    void write_capnp(craftp::ClientConfigCall::Builder&) const override;
    void read_capnp(craftp::ClientConfigCall::Reader&) override { }
    void handle(Handler&) override;
  };
  struct ResyncContext : Context {
    void write_capnp(craftp::ClientConfigCall::Builder&) const override;
    void read_capnp(craftp::ClientConfigCall::Reader&) override { }
    void handle(Handler&) override;
  };
  StateId state_id_;
  Id proximate_server_ {};
  RpcSeqno last_handled_result_ {};
  std::unique_ptr<Context> context_ {};
};

/** A class representing result returned by the server in response to
 * ClientConfigCall.
 */
class ClientConfigResult
  : public ClientRpc,
    public std::enable_shared_from_this<ClientConfigResult> {
public:
  /** Error codes. */
  enum ErrorCode : uint16_t {
    success = uint16_t(craftp::ClientConfigResult::ErrorCode::SUCCESS),
    not_registered = uint16_t(craftp::ClientConfigResult::ErrorCode::NOT_REGISTERED),
    not_a_leader = uint16_t(craftp::ClientConfigResult::ErrorCode::NOT_A_LEADER),
    invalid_rpc_id = uint16_t(craftp::ClientConfigResult::ErrorCode::INVALID_RPC_ID),
    invalid_state_id = uint16_t(craftp::ClientConfigResult::ErrorCode::INVALID_STATE_ID)
  };
  /** Default constructor, constructs a stateless ClientConfigResult. */
  ClientConfigResult();

  /** Construct a ClientConfigResult.
   * @param params ClientResultParams.
   */
  ClientConfigResult(const ClientResultParams& params, ErrorCode ec);
  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  /** Return an error code. */
  ErrorCode error_code() const { return error_code_; }
  const LeaderInfo& leader() const { return current_leader_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  ErrorCode error_code_ {};
  LeaderInfo current_leader_ {};
};

class ClientFeedbackCall
  : public ClientRpc,
    public std::enable_shared_from_this<ClientFeedbackCall> {
public:
  ClientFeedbackCall()
    : ClientRpc(Rpc::client_feedback_call)
    , state_id_()
    , last_committed_()
  {
  }

  ClientFeedbackCall(const Id& id, IncarnationId incarnation,
                     const StateId& state_id, Index last_committed)
      : ClientRpc(Rpc::client_feedback_call, id, RpcId(), incarnation)
      , state_id_(state_id)
      , last_committed_ (last_committed)
  {
  }
  void accept(RpcVisitor& visitor) const override
  {
    visitor.visit(shared_from_this());
  }
  IncarnationId incarnation() const { return incarnation_; }
  const StateId& state_id() const { return state_id_; }
  Index last_committed() const { return last_committed_; }

private:
  void do_write_capnp(craftp::Rpc::Builder&) const override;
  void do_read_capnp(craftp::Rpc::Reader&) override;
  StateId state_id_;
  Index last_committed_;
};

/**
 * Make client request result from result event.
 *
 * @param id     ID of the Target of the RPC.
 * @param event  the Event corresponding to client request.
 *
 * @return ClientRequestResult reconstructed from RequestEvent.
 */
std::shared_ptr<const craft::ClientRequestResult>
make_result(const craft::Id& target,
            const craft::RequestEvent& event);

} // namespace craft

#endif // CRAFT_CLIENT_RPC_HPP
