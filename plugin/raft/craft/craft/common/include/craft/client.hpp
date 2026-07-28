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

#pragma once
#ifndef CRAFT_CLIENT_HPP
#define CRAFT_CLIENT_HPP

#include "client_persistent_state.hpp"
#include "client_info.hpp"
#include "clock.hpp"
#include "io_service.hpp"
#include "ptree.hpp"
#include "io_service_handler.hpp"
#include "leader_tracker.hpp"
#include "persistent_store.hpp"
#include "rpc_pipeline.hpp"
#include "rpc_visitor.hpp"
#include "craft/event.hpp"
#include "craft/state_id.hpp"


namespace craft {

// Forward declarations
class RegisterClientResult;
class DeregisterClientResult;

/** @class ClientHandler
 *
 * An interface to notify the result of client request.
 */
class ClientHandler {
public:
  virtual ~ClientHandler() = default;
  /* @todo Remove on_connect, on_disconnect */
  virtual void on_client_connect(const ServiceList&) = 0;
  virtual void on_client_disconnect() = 0;
  enum error_code { success, cert_failed, canceled };
  /** Called when the request result is received from the Leader.
   *
   * @param rpc_id RpcId matching the request.
   * @param ec Error code.
   * @param cert_meta Certification meta data associated to the result.
   */
  virtual void on_result(
    const RpcId& rpc_id, error_code ec, const Buffer& cert_meta)
    = 0;
};


class Client : public IoServiceHandler,
               public LeaderTrackerHandler,
               public RpcVisitor {
public:
  struct Params {
    /** Maximum number of request bytes in RPC pipeline. If this limit
     * is exceeded, the Client waits for response from the Leader before
     * sending more requests. */
    unsigned int max_pipeline_depth{RpcPipeline::default_max_depth};
  };
  /**
   * Construct Client.
   *
   * @param ios IoService
   * @param id Identifier
   * @param leader_tracker Leader tracker
   * @param state_store Store to save persistent state.
   * @param params Client Params
   */
  Client(IoService& ios, const Id& id,
         const StateId& state_id,
    const std::shared_ptr<LeaderTracker>& leader_tracker,
    PersistentStore& state_store, const Params& params);

  ~Client() override;

  /**
   * Recover cliend state. This must be called every time
   * before connecting to the cluster.
   */
  void recover();
  /**
   * Close client. This call clears the object state but does not
   * remove persistent state.
   */
  void close();
  void destroy();
  // Register client to cluster

  enum result_status { success, already_exists, does_not_exist, unknown };
  using result_handler_type = std::function<void(result_status)>;

  /** Parameters for client session. These are communicated to the
   * leader when the session is registered. */
  struct SessionParams {
    /** Client session timeout. If the client does not show any
     * activity within this time period, the leader terminates the
     * session associated to this client. */
    Clock::duration session_timeout { std::chrono::seconds(15) };
    /** Opaqual application meta data. */
    Buffer app_meta {};
    /** Client capabilities flags, from ClientInfo::Capabilities */
    uint32_t capabilities { 0 };
    /** Server closest to this client in terms of some metric.
     * Good candidates for this metric are network latency, physical location,
     * or some other metric that can be used to select the server closest
     * to the client. The given value remains valid for the duration of the
     * client session.
     *
     * This is used to optimize consensus protocol performance in internal
     * server-server communication. */
    craft::Id proximate_server {};
  };

  /** Register client session to the cluster.
   * @param handler Result handler function.
   * @param session_params Client session parameters. */
  void register_client(
    result_handler_type handler, const SessionParams& session_params);

  /**
   * Unregister client from cluster
   *
   * @param result_handler Handler which will be invoked when the
   *                       unregistration is complete.
   *
   */
  void unregister_client(result_handler_type);

  void on_leader_change() override;

  /**
   * Send feedback message directly to the Leader (bypassing
   * RpcPipeline entirely).  The application should call this method
   * periodically or after applying committed events.  The feedback
   * sending is silently skipped if the client is not in s_registered
   * state or no leader is known.
   *
   * @param last_committed the index of the last event committed by the client
   */
  void send_feedback(Index last_committed);

  // RPC handlers
  void on_rpc(const RegisterClientResult&);
  void on_rpc(const DeregisterClientResult&);
  void on_rpc(const ClientRequestResult&,
    const std::shared_ptr<const ClientRequestResult>&);
  void on_rpc(const ClientConfigResult&);
  // RPC visitors
  using RpcVisitor::visit;

  void visit(const std::shared_ptr<const RegisterClientResult>& rpc) override
  {
    on_rpc(*rpc);
  }

  void visit(const std::shared_ptr<const ClientRequestResult>& rpc) override
  {
    on_rpc(*rpc, rpc);
  }

  void visit(const std::shared_ptr<const DeregisterClientResult>& rpc) override
  {
    on_rpc(*rpc);
  }

  void visit(const std::shared_ptr<const ClientConfigResult>& rpc) override
  {
    on_rpc(*rpc);
  }

  // client handler interface
  void register_handler(ClientHandler* handler);

  void unregister_handler(ClientHandler* handler);
  /**
   * Send a client request to cluster. The call will return
   * a rpc_id corresponding to request.
   *
   * Succesful return from this method *does not*
   * guarantee that the request will ever be replicated.
   * Client will try to send all requests to leader until
   * leader returns success or client is shut down. To ensure
   * that the request is actually replicated an application
   * must query state machine with returned rpc_id.
   *
   * @param buffer Continuous buffer of request data.
   * @param last_committed_index Last index the client application has
   *        committed. If non-zero, the leader uses this to update flow
   *        control state for this client.
   *
   * @return Valid rpc_id corresponding to request.
   */
  RpcId request(const ConstBuffer& buffer, Index last_committed_index);

  /**
   * Make a read request. The call returns rpc_id corresponding
   * to the request.
   *
   * @param buffer Continuous buffer of request data.
   * @param last_committed_index Last index the client application has
   *        committed. If non-zero, the leader uses this to update flow
   *        control state for this client.
   *
   * @return Rpc_id corresponding to the read request.
   */
  RpcId read_request(const ConstBuffer& buffer, Index last_committed_index);

  /**
   * Record the ClientRequestResult constructed from RequestEvent.
   *
   * @param id     ID of the Target of the RPC.
   * @param event  the Event corresponding to client request.
   *
   */
  void deliver_result(const craft::Id& target,
                      const craft::RequestEvent& event);

  /**
   * Desynchronize client, remove it from flow control
   */
  RpcId desync();

  /**
   * Resynchronize client, add it to flow control.
   */
  RpcId resync();

  std::string results() const
  {
    std::ostringstream oss;
    for (size_t i(0); i < results_.size(); ++i) {
      oss << "type: " << i << ": " << results_[i];
    }
    return oss.str();
  }

  class connection_handler : public IoServiceConnectionHandler {
  public:
    connection_handler(Client& client)
      : client_(client)
    {
    }
    void on_event(const std::string&) override { }
    void on_connect(const ServiceList& service_list) override;
    void on_disconnect(const ServiceList& service_list) override;

  private:
    Client& client_;
  };

  /**
   * Return current incarnation of the client instance.
   */
  IncarnationId incarnation() const;

  /**
   * Return ptree representation of the client status.
   */
  Ptree as_ptree() const;

private:
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;
  void invoke_result_handler(RpcSeqno seqno, result_status status)
  {
    auto rhi(result_handlers_.find(seqno));
    if (rhi != result_handlers_.end()) {
      if (rhi->second) {
        rhi->second(status);
      }
      result_handlers_.erase(rhi);
    }
  }
  void cancel_timers_if_pipeline_empty();
  IoService& io_service_;
  PersistentStore& state_store_;
  ClientPersistentState persistent_state_;
  StateId state_id_;
  Index session_token_;
  enum connection_state {
    s_closed,
    s_registering,
    s_registered,
    s_unregistering
  };
  enum connection_state connection_state_;
  const char* connection_state_str() const;
  std::shared_ptr<LeaderTracker> leader_tracker_;
  struct inspect;
  std::unique_ptr<inspect> inspect_;
  RpcPipeline pipeline_;
  RpcPipeline::call_handler_type pipeline_call_handler_;
  RpcPipeline::result_handler_type pipeline_result_handler_;
  ClientHandler* handler_;
  std::vector<size_t> results_;
  // Server which is known to be closest tho this client or
  // nil if not known.
  Id proximate_server_;
  RpcSeqno last_handled_result_;
  std::shared_ptr<connection_handler> connection_handler_;
  Seqmap<RpcSeqno, result_handler_type> result_handlers_;
  struct stats {
    size_t bytes_sent { 0 };
    size_t requests_sent { 0 };
    size_t read_requests_sent { 0 };
  } stats_;
};
} // namespace craft

#endif // CRAFT_CLIENT_HPP
