#define BOOST_BIND_GLOBAL_PLACEHOLDERS

/* Copyright 2022 Codership Oy <http://www.codership.com>
   Copyright 2025,2026 MariaDB Corporation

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

#include <mysql/plugin_raft_replication.h>

#include <atomic>
#include <cstdio>
#include "raft_service.h"
#include "raft_helpers.h"
#include "raft_logger.h"
#include "raft_server_manager.h"
#include "raft_state.h"
#include "raft_tls_stream.h"
#include "raft_write_set.h"

#include "mraft_protocol.capnp.h"
#include "mraft/capnp_helpers.hpp"
#include "mraft/capnp_handlers.hpp"
#include "mraft/cert_meta.hpp"
#include "mraft/default_ports.hpp"
#include "mraft/grastate.hpp"
#include "mraft/seqno.hpp"
#include "mraft/state_id.hpp"
#include "mraft/sst_protocol.hpp"

#define MYSQL_SERVER
#include "mariadb.h"

#include "craft/client.hpp"
#include "craft/cluster_io_service.hpp"
#include "craft/event.hpp"
#include "craft/latency_tracker.hpp"
#include "craft/log_observer.hpp"
#include "craft/seqmap.hpp"
#include "craft/persistent_file_store.hpp"
#include "craft/ptree.hpp"
#include "craft/rpc_id.hpp"

#include <boost/asio/io_context.hpp>
#include "raft_endpoints.h"

#include <boost/circular_buffer.hpp>
#include <boost/exception/diagnostic_information.hpp>
#include <boost/optional.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <condition_variable>
#include <fstream>

/* Raft status variables/counters. These are exposed to raft.cc,
 * so not in anonymous namespace. */
Raft_status raft_status;
Raft_event_store_status raft_event_store_status;
Raft_flow_control_status raft_flow_control_status;
Raft_applied_event_memory_status raft_applied_event_memory_status;
Raft_server_latency_status raft_server_latency_status_data;
Raft_event_batch_status raft_event_batch_status_data;
craft::LatencyTracker raft_local_write_set_latency_tracker;
static std::mutex raft_local_write_set_latency_mutex;
craft::LatencyTracker raft_apply_latency_tracker;
static std::mutex raft_apply_latency_mutex;
static craft::Seqmap<int64_t, craft::Clock::TimePoint> raft_apply_start_times;

static std::mutex io_service_observer_mutex;
static std::map<intptr_t, Raft_cluster_connection> cluster_connections;
static std::map<std::string, Raft_timer> timers;
static std::map<craft::Rpc::type_id, Raft_rpc_msg> rpc_sent;

rrp_handler_t *server_handlers;

static class Raft_io_service_status_observer
    : public craft::ClusterIoService::StatusObserver
{
  void notify_connected(
      const craft::ClusterIoService::StatusObserver::Connection &conn) override
  {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    cluster_connections[intptr_t(conn.id)]= Raft_cluster_connection{
      intptr_t(conn.id),
      conn.local_endpoint,
      conn.remote_endpoint,
      0
    };

    if (server_handlers && server_handlers->notify_connected)
    {
      rrp_const_buf_t local_addr_buf{conn.local_endpoint.data(), conn.local_endpoint.size()};
      rrp_const_buf_t remote_addr_buf{conn.remote_endpoint.data(), conn.remote_endpoint.size()};
      std::string s = conn.scheme;
      rrp_const_buf_t scheme_buf{s.data(), s.size()};
      server_handlers->notify_connected(server_handlers->context, conn.id,
                                        scheme_buf, local_addr_buf, remote_addr_buf);
    }

    raft::log_info() << "Connected " << conn.local_endpoint << " to " << conn.remote_endpoint;
  }
  void
  notify_disconnected(craft::ClusterIoService::StatusObserver::ConnectionId id) override
  {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    auto it= cluster_connections.find(intptr_t(id));
    if (it != cluster_connections.end()) {
      raft::log_info() << "Disconnected " << it->second.local_endpoint << " from " << it->second.remote_endpoint;
      cluster_connections.erase(it);
    }

    if (server_handlers && server_handlers->notify_disconnected)
    {
      server_handlers->notify_disconnected(server_handlers->context, id);
    }
  }
  void notify_send_buffer_size(
      craft::ClusterIoService::StatusObserver::ConnectionId id, size_t size) override
  {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    auto it= cluster_connections.find(intptr_t(id));
    if (it != cluster_connections.end())
    {
      it->second.send_buffer_size= size;
    }
  }

  void notify_rpc_send(const std::shared_ptr<const craft::Rpc> &msg,
                       const craft::Id &target,
                       size_t bytes_transferred) override
  {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    auto it= rpc_sent.find(msg->type());
    if (it == rpc_sent.end())
    {
      it= rpc_sent
              .insert(std::make_pair(
                  msg->type(),
                  Raft_rpc_msg{craft::Rpc::type_str(msg->type()), 0, 0}))
              .first;
    }
    ++it->second.count;
    it->second.bytes_transferred += bytes_transferred;
  }

  void notify_timer_start(const char *name,
                          craft::Clock::time_point expires_at) override
  {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    timers[name]= {name, expires_at};
  }

  void notify_timer_stop(const char *name) override {
    std::lock_guard<std::mutex> lock{io_service_observer_mutex};
    timers.erase(name);
  }
} io_service_status_observer;

static struct Raft_leader_tracker_status_observer
    : public craft::LeaderTrackerHandler
{
  Raft_leader_tracker_status_observer() {
    memset(&current_leader_node_id, 0, sizeof(current_leader_node_id));
    current_leader_term = 0;
  }
  void on_leader_change() override {
    const auto& cur_leader_str= leader_tracker->current_leader().id().to_string();
    const auto& cur_leader_term= leader_tracker->current_leader().term();
    std::lock_guard<std::mutex> lock{mutex};
    strncpy(current_leader_node_id, cur_leader_str.c_str(),
            sizeof(current_leader_node_id) - 1);
    current_leader_term = cur_leader_term.get();
  }
  std::shared_ptr<craft::LeaderTracker> leader_tracker;
  static char current_leader_node_id[40];
  static std::atomic<long long> current_leader_term;
  static std::mutex mutex;
} leader_tracker_status_observer;

std::mutex Raft_leader_tracker_status_observer::mutex{};
char Raft_leader_tracker_status_observer::current_leader_node_id[40];
std::atomic<long long> Raft_leader_tracker_status_observer::current_leader_term = 0;

void raft_get_current_leader_node_id(char *buf, size_t len)
{
  std::lock_guard<std::mutex> lock{Raft_leader_tracker_status_observer::mutex};
  strncpy(buf, Raft_leader_tracker_status_observer::current_leader_node_id,
          len);
}

long long raft_get_current_leader_term()
{
  return Raft_leader_tracker_status_observer::current_leader_term.load(
      std::memory_order_relaxed);
}

/* Version and build/source revision last reported by the local
   mariadb-raft-server process, parsed from its own startup log line
   (see Raft_replication_server_manager::log_raft_server_line()).
   Written from the stderr reader thread, read from SQL threads via
   SHOW STATUS. */
struct Raft_server_process_status
{
  static char server_version[32];
  static char server_revision[41];
  static std::mutex mutex;
};

std::mutex Raft_server_process_status::mutex{};
char Raft_server_process_status::server_version[32]= "unknown";
char Raft_server_process_status::server_revision[41]= "unknown";

void raft_get_server_version(char *buf, size_t len)
{
  std::lock_guard<std::mutex> lock{Raft_server_process_status::mutex};
  snprintf(buf, len, "%s", Raft_server_process_status::server_version);
}

void raft_get_server_revision(char *buf, size_t len)
{
  std::lock_guard<std::mutex> lock{Raft_server_process_status::mutex};
  snprintf(buf, len, "%s", Raft_server_process_status::server_revision);
}

void raft_set_server_version_revision(const std::string &version,
                                       const std::string &revision)
{
  if (version.size() >= sizeof(Raft_server_process_status::server_version))
    raft::log_warn() << "raft-server version '" << version
                      << "' truncated to fit status variable";
  if (revision.size() >= sizeof(Raft_server_process_status::server_revision))
    raft::log_warn() << "raft-server revision '" << revision
                      << "' truncated to fit status variable";

  std::lock_guard<std::mutex> lock{Raft_server_process_status::mutex};
  snprintf(Raft_server_process_status::server_version,
           sizeof(Raft_server_process_status::server_version), "%s",
           version.c_str());
  snprintf(Raft_server_process_status::server_revision,
           sizeof(Raft_server_process_status::server_revision), "%s",
           revision.c_str());
}

Raft_local_write_set_latency_status raft_get_local_write_set_latency_status()
{
  Raft_local_write_set_latency_status status;
  const auto now= std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(raft_local_write_set_latency_mutex);
  status.p50_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_local_write_set_latency_tracker.p50(now))
                     .count();
  status.p99_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_local_write_set_latency_tracker.p99(now))
                     .count();
  status.p999_us= std::chrono::duration_cast<std::chrono::microseconds>(
                      raft_local_write_set_latency_tracker.p999(now))
                      .count();
  status.max_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_local_write_set_latency_tracker.max(now))
                     .count();
  return status;
}

Raft_apply_latency_status raft_get_apply_latency_status()
{
  Raft_apply_latency_status status;
  const auto now= std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(raft_apply_latency_mutex);
  status.p50_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_apply_latency_tracker.p50(now))
                     .count();
  status.p99_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_apply_latency_tracker.p99(now))
                     .count();
  status.p999_us= std::chrono::duration_cast<std::chrono::microseconds>(
                      raft_apply_latency_tracker.p999(now))
                      .count();
  status.max_us= std::chrono::duration_cast<std::chrono::microseconds>(
                     raft_apply_latency_tracker.max(now))
                     .count();
  return status;
}

/**
   Replication service class always called from within the single IO service
   thread, so no internal synchronization required.
*/
class Raft_replication_service : craft::ClientHandler,
                                Raft_state_handler
{
public:
  /* Parameters declared public static to allow making them
     dynamic later. */
  static craft::Client::Params client_params;
  Raft_replication_service(craft::ClusterIoService &io_service,
                          int weight,
                          const Raft_endpoints &endpoints,
                          rrp_handler_t *handler);
  ~Raft_replication_service();
  Raft_replication_service(const Raft_replication_service &)= delete;
  Raft_replication_service &operator=(const Raft_replication_service &)= delete;
  /**
     Bootstrap a new cluster.

     @param cluster_name Name of the new cluster.
   */
  void bootstrap(const std::string &cluster_name,
                 const std::string &node_name,
                 const std::string &incoming_address,
                 const rrp_cluster_config_t& cluster_meta,
                 int64_t provider_position,
                 int64_t bootstrap_seqno);
  /**
     Connect to the cluster.
  */
  void connect(const std::string &cluster_name,
               const std::string &node_name,
               const std::vector<craft::Address> &cluster_addresses,
               const std::string &incoming_address,
               int64_t start_position);

  /**
     Reconnect to the cluster.

     @param index Index of the event to start from.
     @param reconnect_attempts Number of attempts to reconnect to the cluster
                               so far.
  */
  void reconnect(craft::Index index, unsigned int reconnect_attempts= 0);
  /**
     Disconnect from the cluster.
  */
  void disconnect(std::function<void()> disconnected_handler);

  /**
     Deliver non-primary view.
  */
  void deliver_non_primary(craft::Index index, rrp_seqno_t);

  /**
     Deliver disconnected view.

     This is a public method to allow final cleanup in case the service
     thread terminates through exception.

     @params index Index to denote the event which caused disconnection.
  */
  void deliver_disconnected(craft::Index index) override;
  /**
     Perform sync wait
   */
  void sync_wait(rrp_command_handler_t hander);
  /**
     Check apply error consistency with the rest of the group
   */
  void submit_apply_error_vote(rrp_apply_error_t *error);
  void submit_apply_error_vote_with_lock(rrp_apply_error_t* const error)
  {
    std::lock_guard<std::mutex> lock(m_last_committed_mutex);
    submit_apply_error_vote(error);
  }
  /**
     Perform event certification.
  */
  void certify(rrp_write_set_t *write_set, bool (*is_bf_aborted)(void *ctx),
               void *ctx);
  /**
     Release write set
   */
  void release_committed(int64_t position);
  /**
     Report event certification has been canceled.
  */
  void cancel_certify(rrp_write_set_t *write_set);

  void desync(rrp_command_handler_t handler);
  void resync(rrp_command_handler_t handler);
  void pause(rrp_command_handler_t handler);
  void resume(rrp_command_handler_t handler);
  void sst_sent(rrp_seqno_t seqno, int err);

  /* Return property tree describing the replicator internal state. */
  boost::property_tree::ptree as_ptree() const;

  std::string node_id_string() const
  {
    return m_own_id.to_string();
  }
  std::string segment_id_string() const
  {
    std::string segment_id="";
    if (raft_segment_id) {
      segment_id= raft_segment_id;
    }
    return segment_id;
  }
  /* Create node segment_id if given. */
  static craft::SegmentId make_segment_id(const char* segment_id);

private:
  /* Verify that the node id matches the name written in grastate
     if it exists or generate a new one. */
  static craft::Id verify_node_id(mraft::Grastate& grastate);
  /* Persist safe to bootstrap flag in the state file */
  void persist_safe_to_bootstrap(bool safe_to_bootstrap);
  /* Mark node as inconsistent in the state file */
  void disconnect_mark_inconsistent();

  /*
    Client handlers
   */
  void on_client_connect(const craft::ServiceList &) override {}
  void on_client_disconnect() override {}
  void on_result(const craft::RpcId &,
                 craft::ClientHandler::error_code ec,
                 const craft::Buffer &) override;
  /*
    Request handling
   */
  void handle_read(const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::ReadSet::Reader reader);
  void handle_write(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::WriteSet::Reader reader);
  void
  handle_nbo_begin(const std::shared_ptr<const craft::RequestEvent> &event,
                   mraftp::NboBeginData::Reader);
  void handle_nbo_end(const std::shared_ptr<const craft::RequestEvent> &event,
                      mraftp::NboEndData::Reader reader);
  void handle_xa_commit(const std::shared_ptr<const craft::RequestEvent> &event,
                        mraftp::XaData::Reader reader);
  void handle_xa_rollback(const std::shared_ptr<const craft::RequestEvent> &event,
                          mraftp::XaData::Reader reader);
  /* NBO handling helpers */
  void handle_nbo_begin_success(rrp_write_set_t *write_set,
                                craft::RpcSeqno rpc_seqno,
                                craft::IncarnationId incarnation_id);
  void handle_nbo_end_success(rrp_write_set_t *write_set,
                              mraftp::NboEndData::Reader reader);
  bool handle_nbo_end_skip(rrp_write_set_t *write_set,
                           mraftp::NboEndData::Reader reader, bool is_local);
  /* Common write set handling helper */
  template<typename ReaderFunc, typename ProcessFunc>
  bool process_write_set_event(
      const std::shared_ptr<const craft::RequestEvent> &event,
      ReaderFunc read_remote_func,
      ProcessFunc process_func);
  void handle_consistency(rrp_apply_error_t &local_vote);
  void handle_inconsistency(const mraft::VoteResult &meta,
                            rrp_apply_error_t &local_vote);
  void process_vote(const craft::Index &error_position,
                    const craft::Index &last_committed, mraft::Seqno seqno,
                    const mraft::VoteResult &meta, rrp_apply_error_t *local_vote);
  bool
  update_vote_result(const craft::Index &error_position,
                     const mraft::VoteResult &meta,
                     mraft::Seqno seqno);
  void clear_non_passed_vote_results();
  void handle_vote(const std::shared_ptr<const craft::RequestEvent> &event,
                   mraftp::ErrorVote::Reader reader);
  struct Client_config_handler;
  void handle_desync_resync(const craft::ClientConfigEvent &event,
                            int desync_count);

  /* Helper to check if this instance is present in CcEvent client set. */
  bool contains_own_client(const craft::CcEvent &event) const override
  {
    auto is_own_client= [this](const craft::ClientInfo &client) {
      return client.id() == m_own_id &&
             client.incarnation() == m_client->incarnation();
    };
    return std::find_if(event.clients().begin(), event.clients().end(),
                        is_own_client) != event.clients().end();
  }
  bool is_active_donor() const override { return m_sst_request_handle != nullptr; }
  void persist_cc_event(const std::shared_ptr<const craft::CcEvent> &) override;
  void become_connected(const std::shared_ptr<const craft::CertifiedEvent>&) override;
  void deliver_primary(const std::shared_ptr<const craft::CcEvent>&) override;
  void become_primary(const std::shared_ptr<const craft::CcEvent>&) override;
  void deliver_non_primary(const std::shared_ptr<const craft::CcEvent>& event) override;
  void become_synced() override;
  void start_reconnect() override {
    raft::log_info() << "Reconnecting at index " << m_last_applied_index;
    reconnect(m_last_applied_index, 0);
  }
  void deliver_client_config(const std::shared_ptr<const craft::ClientConfigEvent>&) override;

  void deliver_request(const std::shared_ptr<const craft::RequestEvent>&) override;
  void apply_event(const std::shared_ptr<const craft::Event>&) override;

  void connect_log_observer(craft::Index start_position);
  void recover_and_register_client();

  /* True if called from the thread currently driving m_io_service's event
     loop (the Raft IO thread). Every plugin entry point that reaches into
     IO-thread-only state below is marshaled onto that thread first: the
     free functions at the bottom of this file (raft_release_committed,
     raft_desync, raft_certify, ...) call m_io_service.post() before
     touching any Raft_replication_service method, and craft callbacks
     (apply_event, deliver_request, ...) are themselves invoked only from
     within m_io_service's run() loop. Almost all public/IO-thread-only
     methods assert this invariant with DBUG_ASSERT(running_on_io_thread())
     as their first statement instead of taking a lock, so a reviewer or
     reader looking at just that one function does not need to re-derive
     the threading model from the call graph.

     A couple of methods (deliver_disconnected(), as_ptree()) are also
     called directly -- not via post() -- from raft_run()'s crash cleanup
     path, on the IO thread but after m_io_service.stop() has already
     ended run()'s dynamic extent; running_on_io_thread() alone would be
     false there even though nothing else can be running concurrently.
     Those two assert running_on_io_thread() || m_io_service.stopped()
     instead. */
  bool running_on_io_thread() const
  {
    return m_io_service.native_handle().get_executor().running_in_this_thread();
  }

  /* Reasons for keeping the log observer paused. The observer has a single
     paused flag, so the reasons must be tracked here and the observer
     resumed only once the last reason is gone. IO thread only, see
     running_on_io_thread(). */
  enum Log_observer_pause_reason
  {
    /* Waiting for a local NBO END to complete. */
    PAUSE_NBO= 1 << 0,
    /* Applied event memory budget exceeded. */
    PAUSE_MEMORY= 1 << 1
  };
  void pause_log_observer(Log_observer_pause_reason reason);
  void resume_log_observer(Log_observer_pause_reason reason);
  /* Cancel the log observer and drop all pause reasons. LogObserver::cancel()
     clears the observer's own paused flag, so the reasons must go with it. */
  void cancel_log_observer();

  /* Applied event memory accounting. IO thread only, see
     running_on_io_thread().

     Charge the payload of a remote write set which is about to be handed
     to the server, and pause event delivery if the total exceeds
     raft_applied_event_memory_limit. */
  void charge_applied_event(craft::Index index, size_t bytes);
  /* Release everything charged at or below position, and resume event
     delivery if the total dropped to the low watermark. */
  void discharge_applied_events(craft::Index position);
  /* Drop all outstanding charges. Called when the observer is restarted,
     at which point the server side of the apply queue is drained or
     discarded and the charges can no longer be discharged by position. */
  void reset_applied_event_memory();

  /* Methods for leaving the cluster.

     1. Unregister client
        - This will move the server to non-primary when the corresponding
          CcEvent is applied.
     2. Remove server
        - This will remove the server from the cluster.
     3. When the event which removes own server is applied, check whether
        there are servers still running in the cluster. If there are,
        unregister the admin.
   */
  void unregister_client();
  /*
    Connect helper methods.
  */
  ServerManagerStartParams make_start_params(const std::vector<craft::Address>& cluster_addresses) const;
  int64_t connect_recover_position(int64_t provider_position);

  void wakeup_waiters();

  /*
    Report last committed seqno to the leader
  */
  void report_last_committed_seqno();
  /* Record m_last_committed_index as reported to the leader and return it.
     Used whenever the committed index is passed to a client request or
     feedback call, so m_last_reported_committed_index stays in sync. */
  craft::Index report_committed_index();
  /*
    Liveness
   */
  void start_liveness_timer_for_connected();
  void stop_liveness_timer();
  /*
    Session keepalive
   */
  void start_session_keepalive_timer();
  void send_keepalive();
  void stop_session_keepalive_timer();
  /*
    SST server
   */
  void handle_sst_request(const std::shared_ptr<mraft::SstRequestHandle>&);
  bool can_donate_sst(std::string& error_str) const;

  /* NBO tracking */
  void update_grastate_for_nbo();
  int64_t lookup_nbo_begin_seqno(const mraftp::NboEndData::Reader &reader);

  /* Cleanup */
  void cancel_requests();
  void cleanup();

  craft::ClusterIoService &m_io_service;
  std::string m_cluster_name;
  std::string m_node_name;
  std::string m_incoming_address;
  craft::PersistentFileStore m_grastate_store;
  mraft::Grastate m_grastate;
  craft::Id m_own_id;
  craft::SegmentId m_own_segment_id;
  int m_own_prim_index;
  int m_weight;
  craft::Address m_sst_listen_address;    // advertised SST endpoint
  craft::Address m_server_listen_address; // server bind/listen target
  craft::Address m_advertised_address;    // advertised peer endpoint
  // Proxy object for managing the server
  std::unique_ptr<Raft_replication_server_manager> m_server;
  std::shared_ptr<craft::LogObserver> m_log_observer;
  std::shared_ptr<craft::LeaderTracker> m_leader_tracker;
  /* Store for Admin, Client and Server persistent state. */
  craft::PersistentFileStore m_state_store;
  std::unique_ptr<craft::Client> m_client;
  std::shared_ptr<craft::DeadlineTimerState> m_session_keepalive_timer;
  std::shared_ptr<craft::DeadlineTimerState> m_liveness_timer;
  craft::Index m_last_reported_committed_index;

  struct event_visitor;
  std::unique_ptr<event_visitor> m_event_visitor;
  /* Last applied (queued) index. This is used to decide which sync_wait
     handlers can be called. */
  craft::Index m_last_applied_index;
  /* Last committed index. This is used to decide which events were
     successfully committed for inconsistency voting. */
  craft::Index m_last_committed_index;
  /* Mark state inconsistent. */
  bool m_inconsistent;
  /* Protects both m_last_committed_index and m_inconsistent */
  std::mutex m_last_committed_mutex;
  std::deque<
      std::pair<craft::RpcId, std::pair<rrp_command_handler_t, int64_t>>>
      m_sync_wait_handlers;
  std::deque<std::pair<craft::RpcId, rrp_command_handler_t>>
      m_desync_wait_handlers;
  struct LocalRequest
  {
    craft::RpcId rpc_id;
    rrp_write_set_t *write_set;
    craft::Clock::TimePoint submit_time;
  };
  std::deque<LocalRequest> m_local_requests;
  /* Local votes generated before verdict is received are stored here */
  std::map<craft::Index, rrp_apply_error_t *> m_local_votes;
  /* NBO entry tracking both NBO BEGIN and NBO END state.
     Key is seqno from NBO_BEGIN certification result. */
  struct Nbo_entry
  {
    /* NBO BEGIN metadata */
    Nbo_begin_meta begin_meta;
    /* NBO END metadata, valid when completed is true */
    rrp_cert_meta_t end_meta;
    /* Pending local NBO_END write set, nullptr if no local NBO_END pending
       or if NBO has completed */
    rrp_write_set_t *pending_end_ws;
    /* True when NBO END with SUCCESS has been delivered */
    bool completed;

    Nbo_entry()
        : begin_meta{}, end_meta{}, pending_end_ws{nullptr}, completed{false}
    {
    }
  };
  /* NBO tracking map. Key is seqno from NBO_BEGIN certification result.
     Contains metadata for both NBO BEGIN and NBO END, plus pending
     local NBO_END write set pointer. */
  std::map<int64_t, Nbo_entry> m_nbo_map;
  /* Bitmask of Log_observer_pause_reason. IO thread only, see
     running_on_io_thread(). */
  unsigned m_log_observer_pause_reasons{0};
  /* Payload bytes charged per delivered remote write set, keyed by log
     index. Kept in delivery (index) order so that discharging by position
     is a prefix pop. IO thread only, see running_on_io_thread(). */
  struct Applied_event_charge
  {
    craft::Index index;
    size_t bytes;
  };
  std::deque<Applied_event_charge> m_applied_event_charges;
  /* Sum of m_applied_event_charges[].bytes. */
  size_t m_applied_event_bytes{0};
  /* Voting result */
  struct Vote_result {
    /* Error voting result */
    mraft::VoteResult meta;
    /* Seqno associated to voted event, read from Vote */
    mraft::Seqno seqno;
  };
  /* Voting verdicts received before this node applied this log record are
     stored here */
  std::map<craft::Index, Vote_result> m_vote_results;

  rrp_handler_t *m_handler;

  struct States {
    Raft_disconnected m_disconnected;
    Raft_connecting m_connecting;
    Raft_connected m_connected;
    Raft_primary m_primary;
    Raft_paused m_paused;
    Raft_disconnecting m_disconnecting;
    States(Raft_replication_service& service) :
      m_disconnected{service},
      m_connecting{service},
      m_connected{service},
      m_primary{service},
      m_paused{service},
      m_disconnecting{service} {}
  } m_states;

  Raft_state* m_current_state;
  void change_state(Raft_state* next_state);

  mraft::SstServer m_sst_server;
  std::shared_ptr<mraft::SstRequestHandle> m_sst_request_handle;
  std::function<void()> m_disconnect_handler{};
  bool m_disconnect_delivered{false};
  bool m_initialized{false};
};

namespace
{
rrp_cert_result_t make_rrp_cert_result(craft::Certifier::result cert_result)
{
  switch (cert_result)
  {
  case craft::Certifier::result::success:
    return RRP_CERT_SUCCESS;
  case craft::Certifier::result::conflict:
    return RRP_CERT_CONFLICT;
  case craft::Certifier::result::reject:
    return RRP_CERT_REJECT;
  case craft::Certifier::result::skip:
    return RRP_CERT_SKIP;
  case craft::Certifier::result::none:
    return RRP_CERT_NONE;
  }
  MY_ASSERT_UNREACHABLE();
}

static craft::Id make_own_id()
{
  if (!::strcmp(raft_node_id, "auto")) {
    return craft::Id::random();
  }
  return craft::Id{raft_node_id};
}

mraft::CertMeta get_cert_meta(const craft::CertifiedEvent &event)
{
  mraft::CertMeta ret;
  DBUG_ASSERT(!event.cert_meta().empty());
  if (!event.cert_meta().empty())
  {
    const mraft::ReadStatus rs= ret.read(event.cert_meta());
    /* read() logs the specific reason and leaves ret at its default value on
       any non-ok status. ReadStatus::error means a wrong union arm or a
       malformed buffer -- a bug or wire corruption -- so we catch it in debug
       builds. ReadStatus::unknown_arm is an expected forward-compatibility
       passthrough (a newer peer wrote CertResult.unknown) and is tolerated,
       mirroring the ReadOrWriteSet::UNKNOWN handling in deliver_request(). */
    if (rs == mraft::ReadStatus::error)
      DBUG_ASSERT(0);
  }
  return ret;
}

mraft::VoteResult get_vote_result(const craft::RequestEvent &event)
{
  mraft::VoteResult ret;
  DBUG_ASSERT(!event.cert_meta().empty());
  if (!event.cert_meta().empty())
  {
    const mraft::ReadStatus rs= ret.read(event.cert_meta());
    /* See get_cert_meta(): assert on a hard error, tolerate the forward-compat
       unknown_arm, and otherwise use the parsed result. ret keeps its default
       value on any non-ok status. */
    if (rs == mraft::ReadStatus::error)
      DBUG_ASSERT(0);
  }
  return ret;
}

rrp_cert_meta_t make_rrp_cert_meta(const craft::CertifiedEvent& event,
                                   const rrp_id_t cluster_id,
                                   const mraft::CertMeta& meta,
                                   const craft::IncarnationId& incarnation)
{
  rrp_cert_meta_t ret;
  ret.cluster_id= cluster_id;
  ret.id= raft_make_rrp_id(event.rpc_id().id());
  ret.seqno= meta.seqno;
  ret.depends_on= meta.depends_on;
  ret.provider_position= event.index().get();
  return ret;
}

boost::circular_buffer<Raft_cert_failure> cert_failures{100};
std::mutex cert_failures_mutex;

void record_cert_failure(const craft::RequestEvent& event)
{
  auto meta = get_cert_meta(event);
  Raft_cert_failure failure;
  failure.victim_node_id = event.rpc_id().id().to_string();
  failure.victim_log_index = event.index().get();
  failure.annot = meta.annotation;
  failure.victim_key_path= meta.victim_key_path;
  failure.granted_key_path= meta.granted_key_path;
  std::lock_guard<std::mutex> lock(cert_failures_mutex);
  cert_failures.push_back(failure);
}

static craft::Buffer make_app_meta(const std::string &node_name,
                                   const std::string &incoming_address,
                                   const std::string &sst_address)
{
  craft::Buffer ret;
  craft::BufferOutputStream os{ret};
  mraft::write_helper<mraftp::AppMeta>(
      os,
      [node_name, incoming_address, sst_address](auto builder) {
        builder.setVersion(MYSQL_SERVER_VERSION);
        builder.setNodeName(node_name);
        builder.setIncomingAddress(incoming_address);
        builder.setSstAddress(sst_address);
      });
  return ret;
}

static void handle_app_meta(const craft::ConstBuffer& buf,
                            const std::function<void(mraftp::AppMeta::Reader)>& fn)
{
  mraft::handle_helper<mraftp::AppMeta>(buf, fn);
}

} // namespace

struct Raft_replication_service::event_visitor : craft::EventVisitor
{
  event_visitor(Raft_replication_service &service) : m_service(service) {}

  void visit(const std::shared_ptr<const craft::CcEvent> &event) override
  {
    RAFT_LOG_DEBUG_F("replication_service") << "Handling CC event: " << *event;
    m_service.m_current_state->handle_cc(event);
  }

  void visit(const std::shared_ptr<const craft::RequestEvent> &event) override
  {
    m_service.m_current_state->handle_request(event);
  }

  void visit(const std::shared_ptr<const craft::CheckpointEvent>&) override {
    /* Ignored */
  }

  void visit(const std::shared_ptr<const craft::AdminCommandEvent>&) override {
    /* Ignored */
  }

  void
  visit(const std::shared_ptr<const craft::ClientConfigEvent> &event) override
  {
    if (event->rpc_id().id() == m_service.m_own_id &&
        event->incarnation() == m_service.m_client->incarnation())
    {
      m_service.m_current_state->handle_client_config(event);
    }
  }

  void visit(const std::shared_ptr<const craft::UnknownEvent>&) override {
    /* Ignored */
  }

  Raft_replication_service &m_service;
};

craft::Client::Params Raft_replication_service::client_params{};

craft::Address make_local_address()
{

  std::string path { raft_data_dir };
  path += "/raft-server.sock";
  return craft::make_address(path);
}

ServerManagerStartParams Raft_replication_service::make_start_params(const std::vector<craft::Address>& cluster_addresses) const
{
  return ServerManagerStartParams{
      m_grastate.read_cluster_id(),
      cluster_addresses,
      m_own_id,
      m_weight,
      m_server_listen_address,
      m_advertised_address,
      make_local_address(),
      m_cluster_name,
      raft_log_level,
      raft_log_filter,
      raft_flow_control_drift_limit,
      raft_flow_control_max_throttle_rate,
      raft_event_store_file_size,
      raft_event_store_max_memory,
      raft_event_store_max_size,
      raft_heartbeat_timeout,
      raft_follower_timeout,
      raft_candidate_timeout,
      raft_max_candidate_timeout,
      raft_leadership_priority,

      0, // bootstrap_seqno - set explicitly in bootstrap() when needed

      // SSL/TLS parameters
      craft::tls_mode_to_string(raft_resolve_tls_mode()),
      raft_ssl_key ? std::string(raft_ssl_key) : std::string(),
      raft_ssl_cert ? std::string(raft_ssl_cert) : std::string(),
      raft_ssl_client_key ? std::string(raft_ssl_client_key) : std::string(),
      raft_ssl_client_cert ? std::string(raft_ssl_client_cert) : std::string(),
      raft_ssl_ca ? std::string(raft_ssl_ca) : std::string(),
      raft_ssl_capath ? std::string(raft_ssl_capath) : std::string(),
      raft_ssl_crl ? std::string(raft_ssl_crl) : std::string(),
      raft_ssl_crlpath ? std::string(raft_ssl_crlpath) : std::string(),
      raft_tls_version_list(raft_tls_version),
      raft_ssl_cipher ? std::string(raft_ssl_cipher) : std::string(),
      raft_ssl_ciphersuites ? std::string(raft_ssl_ciphersuites) : std::string(),
      raft_ssl_verify_depth,
      raft_ssl_verbose,
      raft_log_durability[raft_log_durability_names],
      m_own_segment_id,
  };
}

static const char *raft_state_file_name= "raft_node_state.ini";

Raft_replication_service::Raft_replication_service(
    craft::ClusterIoService &io_service, int weight,
    const Raft_endpoints &endpoints, rrp_handler_t *handler)
    : m_io_service{io_service}, m_cluster_name{}, m_node_name{},
      m_grastate_store{"./", "grastate.dat"},
      m_grastate{m_grastate_store}, m_own_id{verify_node_id(m_grastate)},
      m_own_segment_id{make_segment_id(raft_segment_id)},
      m_weight{weight}, m_sst_listen_address{endpoints.advertised_sst},
      m_server_listen_address{endpoints.bind_server},
      m_advertised_address{endpoints.advertised_server},
      m_server{std::make_unique<Raft_replication_server_manager>()},
      m_log_observer{std::make_shared<craft::LogObserver>(m_io_service)},
      m_leader_tracker{
          std::make_shared<craft::LeaderTracker>(m_io_service, m_own_id, "")},
      m_state_store{"./", raft_state_file_name},
      m_client{std::make_unique<craft::Client>(
          m_io_service, m_own_id,
          mraft::get_state_id(raft_data_dir, raft_state_file_name),
          m_leader_tracker, m_state_store, client_params)},
      m_session_keepalive_timer{std::make_shared<craft::DeadlineTimerState>(
          m_io_service, "session-keepalive")},
      m_liveness_timer{std::make_shared<craft::DeadlineTimerState>(
          m_io_service, "liveness")},
      m_last_reported_committed_index{},
      m_event_visitor{std::make_unique<event_visitor>(*this)},
      m_last_applied_index{0}, m_last_committed_index{0}, m_inconsistent{true},
      m_last_committed_mutex{}, m_sync_wait_handlers{},
      m_desync_wait_handlers{}, m_local_requests{}, m_local_votes{},
      m_vote_results{}, m_handler{handler}, m_states{*this},
      m_current_state{&m_states.m_disconnected},
      m_sst_server{m_io_service,
                   [this](auto handle) { handle_sst_request(handle); }},
      m_sst_request_handle{}
{
  raft::log_info() << "Starting with node_id " << m_own_id;
  /* Only a valid state file makes the node state comparable with the
   * group. A missing file means a node that has not been initialized yet, a
   * nil cluster id is how an inconsistent node is marked, see
   * disconnect_mark_inconsistent(). Either way, state transfer is required,
   * and only a successful SST (or bootstrap) clears this. */
  if (!m_grastate.exists() || m_grastate.read_cluster_id().is_nil())
  {
    if (m_grastate.exists())
    {
      raft::log_warn() << "Node state is inconsistent with the group, "
                          "state transfer is required.";
    }
    else
    {
      raft::log_info() << "Node state is not initialized, "
                          "state transfer or bootstrap is required.";
    }
    m_handler->handle_inconsistency(m_handler->context, true);
  }
  else
  {
    m_inconsistent= false;
  }
  if (m_grastate.exists() && !m_grastate.read_safe_to_recover())
  {
    CRAFT_RUNTIME_ERROR("The node is not safe to recover. Remove "
                        "grastate.dat and restart.");
  }
  m_io_service.register_status_observer(&io_service_status_observer);
  // TODO: Move this into server
  // m_flow_control.register_status_observer(&flow_control_status_observer);
  m_client->register_handler(this);
  leader_tracker_status_observer.leader_tracker = m_leader_tracker;
  m_leader_tracker->register_passive_handler(&leader_tracker_status_observer);
  m_initialized= true;
}

Raft_replication_service::~Raft_replication_service() {
  m_leader_tracker->deregister_handler(&leader_tracker_status_observer);
  leader_tracker_status_observer.leader_tracker= nullptr;
  m_client->unregister_handler(this);
  // m_flow_control.deregister_status_observer(&flow_control_status_observer);
  m_io_service.deregister_status_observer(&io_service_status_observer);
}

struct Raft_replication_service::Client_config_handler
    : craft::ClientConfigEvent::Handler
{

  void handle_desync(const craft::Id &, int desync_count) override
  {
    /* The event contains value of previous desync counter, increment for
       current value. */
    m_service.handle_desync_resync(*m_event, desync_count + 1);
  }
  void handle_resync(const craft::Id &, int desync_count) override
  {
    /* The event contains value of previous desync counter, decrement for
       current value. The counter may be zero if the node does resync in
       different incarnation than desync. */
    m_service.handle_desync_resync(*m_event, std::max(desync_count - 1, 0));
  }

  Client_config_handler(Raft_replication_service &service,
          const std::shared_ptr<const craft::ClientConfigEvent> &event)
      : m_service{service}, m_event{event}
  {
  }

private:
  Raft_replication_service &m_service;
  const std::shared_ptr<const craft::ClientConfigEvent> &m_event;
};

/* Initialize node ID depending on configuration and state file */
craft::Id Raft_replication_service::verify_node_id(mraft::Grastate& grastate)
{
  craft::Id own_id;
  /* Starting from clean state. */
  if (!grastate.exists()) {
    own_id = make_own_id();
    DBUG_ASSERT(!own_id.is_nil());
    return own_id;
  }

  auto gra_node_id = grastate.read_node_id();
  /* Placeholder file written by mariadb-raft-sst */
  if (gra_node_id.is_nil()) {
    own_id= make_own_id();
    DBUG_ASSERT(!own_id.is_nil());
    return own_id;
  }

  /* Random UUID is generated whenever the state file is removed.
   * Respect what is in the grastate.dat. */
  if (std::string(raft_node_id) == "auto") {
    DBUG_ASSERT(!gra_node_id.is_nil());
    return gra_node_id;
  }

  /* Previously existed state does not match the configuration. */
  if (gra_node_id != craft::Id{raft_node_id})
  {
    CRAFT_RUNTIME_ERROR(
        "Node ID " << raft_node_id
                   << " does not match the node_id in grastate.dat "
                   << gra_node_id
                   << ". Either remove the grastate.dat to reinitialize the "
                      "node state through SST or change "
                      "raft-node-id to match the grastate.dat");
  }
  DBUG_ASSERT(!gra_node_id.is_nil());
  return gra_node_id;
}

/* Initialize segmentId depending on configuration  */
craft::SegmentId Raft_replication_service::make_segment_id(const char* segment_id)
{
  if (!segment_id)
      return craft::SegmentId{};
  return craft::SegmentId{raft_segment_id};
}

void Raft_replication_service::persist_safe_to_bootstrap(bool safe_to_bootstrap)
{
  if (m_grastate.read_safe_to_bootstrap() != safe_to_bootstrap)
  {
    m_grastate.write(m_grastate.read_node_id(), m_grastate.read_cluster_id(),
                     safe_to_bootstrap, m_grastate.read_last_event_index(),
                     m_grastate.read_safe_to_recover());
  }
}

void Raft_replication_service::disconnect_mark_inconsistent()
{
  DBUG_ASSERT(!m_last_committed_mutex.try_lock());

  if (!m_inconsistent)
  {
    /* Tell the server before the disconnect is posted so that the state is
     * visible by the time the node is seen as disconnected. */
    m_handler->handle_inconsistency(m_handler->context, true);
    auto ret= (m_io_service.post([this](auto ec) {
      if (ec)
      {
        /* The IO service was stopped and all operations
         * were canceled. But make sure to clear grastate! */
        m_grastate.write(craft::Id::nil(), craft::Id::nil(), false, -1, true);
        return;
      }
      /* NOTE: this strongly relies on Raft_replication_service::disconnect()
       * to call the handler even if m_current state is disconnected */
      disconnect([this]() {
        m_grastate.write(craft::Id::nil(), craft::Id::nil(), false, -1, true);
      });
    }));
    if (!ret)
    {
      std::ostringstream oss;
      oss << "Failed to send disconnect after inconsistency.";
      m_grastate.write(craft::Id::nil(), craft::Id::nil(), false, -1, true);
      throw craft::RuntimeError(oss.str());
    }
    m_inconsistent= true;
  }
}

void Raft_replication_service::bootstrap(const std::string &cluster_name,
                                        const std::string &node_name,
                                        const std::string &incoming_address,
                                        const rrp_cluster_config_t& cluster_config,
                                        int64_t start_position,
                                        int64_t bootstrap_seqno)
{
  DBUG_ASSERT(running_on_io_thread());
  m_io_service.set_cluster_name(cluster_name);

  /* Determine start_index before grastate.dat is created. This follows Galera convention where
   * bootstrap process starts the cluster from scratch if grastate.dat
   * is missing. */
  start_position= m_grastate.exists() ? start_position : 0;

  if (m_grastate.exists() && !m_grastate.read_safe_to_bootstrap())
  {
    m_grastate.warn_not_safe_to_bootstrap();
    throw craft::RuntimeError("This node is not safe to bootstrap the cluster");
  }

  m_cluster_name= cluster_name;
  m_node_name= node_name;
  m_incoming_address= incoming_address;

  change_state(&m_states.m_connecting);
  m_liveness_timer->expires_from_now(
      std::chrono::milliseconds(raft_liveness_timeout), [this]() {
        raft::log_info() << "raft_liveness_timeout ("
                         << raft_liveness_timeout
                         << "ms) in bootstrap, reconnecting...";
        deliver_non_primary(m_last_applied_index, 0);
        reconnect(m_last_applied_index);
      });

  /* Create cluster meta (todo extract) */
  craft::Buffer cluster_meta;
  craft::Id cluster_id{};
  if (m_grastate.exists()) {
    cluster_id = m_grastate.read_cluster_id();
  }
  if (cluster_id.is_nil()) {
    /* Generate new cluster ID */
    cluster_id= craft::Id::random();
  }
  m_grastate.write(m_own_id, cluster_id, true, start_position, true);
  /* The state file is valid now, the bootstrapping node defines the state
   * of the group. */
  {
    std::lock_guard<std::mutex> lock(m_last_committed_mutex);
    m_inconsistent= false;
  }
  m_handler->handle_inconsistency(m_handler->context, false);

  craft::BufferOutputStream os{cluster_meta};
  mraft::write_helper<mraftp::ClusterMeta>(
      os, [cluster_id, cluster_config](auto &builder) {
        builder.setClusterId(craft::id_reader(cluster_id));

        builder.setWsrepGtidDomainId(cluster_config.wsrep_gtid_domain_id);
      });

  ServerManagerStartParams start_params = make_start_params({});
  start_params.cluster_id = cluster_id;
  start_params.bootstrap_seqno = bootstrap_seqno;

  ClusterMeta cluster_meta_struct{
      cluster_id,
      cluster_config.wsrep_gtid_domain_id
  };

  m_server->bootstrap(start_params, start_position, cluster_meta_struct,
      [this, start_position](craft::ErrorCode ec, const std::string &message,
                             craft::Index initial_position) {
        if (ec)
        {
          CRAFT_RUNTIME_ERROR("Bootstrap failed: " << ec << ": " << message);
        }
        m_last_applied_index= initial_position;
        m_io_service.cluster_connect(craft::Id(), make_local_address());
        connect_log_observer(initial_position);
      });
}

static std::vector<craft::Address> make_cluster_address_list(
  const std::string& cluster_address)
{
  std::vector<craft::Address> ret;
  std::stringstream ss{cluster_address};
  std::string addr;
  while (std::getline(ss, addr, ','))
  {
    auto address= craft::resolve_address(addr, mraft::DEFAULT_SERVER_PORT);
    if (!address)
    {
      raft::log_warn() << "Failed to resolve cluster address: " << addr;
      continue;
    }
    ret.emplace_back(address.value());
  }
  return ret;
}

void Raft_replication_service::connect(const std::string &cluster_name,
                                       const std::string &node_name,
                                       const std::vector<craft::Address> &addrs,
                                       const std::string &incoming_address,
                                       int64_t start_position)
{
  DBUG_ASSERT(running_on_io_thread());
  m_io_service.set_cluster_name(cluster_name);

  change_state(&m_states.m_connecting);
  m_cluster_name= cluster_name;
  m_node_name= node_name;
  m_incoming_address= incoming_address;

  m_last_applied_index= start_position;

  m_liveness_timer->expires_from_now(
      std::chrono::milliseconds(raft_liveness_timeout), [&]() {
        std::lock_guard<std::mutex> lock(m_last_committed_mutex);
        if (m_inconsistent) {
          RAFT_LOG_DEBUG_F("replication_service")
              << "Not reconnecting on inconsistency";
          return;
        }
        CRAFT_RUNTIME_ERROR("Failed to connect, timeout expired");
      });
  if (!m_grastate.exists() || m_grastate.read_cluster_id().is_nil())
  {
    CRAFT_RUNTIME_ERROR("Failed to connect, cluster_id is not set. "
                        "Remove grastate.dat file before trying again.");
  }
  ServerManagerStartParams start_params = make_start_params(addrs);

  m_server->start(start_params, start_position,
      [this, start_position](const auto ec, const std::string &message) {
        if (ec)
        {
          craft::log_warn() << "Failed to start server: " << ec.message()
                           << ": " << message;
          deliver_disconnected(start_position);
        }
        connect_log_observer(start_position);
      });

  /* Hand the local Unix socket and the TCP peer addresses to the
   * LeaderTracker as one authoritative set. The tracker drives reconnects
   * for every entry on a periodic timer, so the local cluster_connect
   * link is restored automatically after a transient partition. */
  std::vector<craft::Address> tracker_addrs { make_local_address() };
  tracker_addrs.insert(tracker_addrs.end(), addrs.begin(), addrs.end());
  m_leader_tracker->update_cluster_addresses(tracker_addrs);

  std::for_each(addrs.begin(), addrs.end(), [this](const auto &addr) {
    const auto result= m_io_service.cluster_connect(craft::Id(), addr);
    if (result != craft::IoService::cluster_connect_result::success)
    {
      CRAFT_RUNTIME_ERROR("Failed to connect to cluster with the address '"
                          << addr << "'");
    }
  });
}

void Raft_replication_service::reconnect(craft::Index index,
                                        unsigned int reconnect_attempts)
{
  DBUG_ASSERT(running_on_io_thread());
  if (reconnect_attempts >= raft_max_reconnect_attempts)
  {
    CRAFT_RUNTIME_ERROR("Failed to reconnect after "
                        << raft_max_reconnect_attempts << " attempts");
  }
  raft::log_info() << "Reconnecting to the cluster at index " << index;
  RAFT_LOG_DEBUG_F("replication_service_keepalive")
      << "Keepalive timer state: is_active: "
      << m_session_keepalive_timer->is_active()
      << " remaining until expiration: "
      << m_session_keepalive_timer
             ->remaining_until_expiration<std::chrono::milliseconds>()
             .count();

  stop_liveness_timer();
  stop_session_keepalive_timer();
  change_state(&m_states.m_disconnected);
  m_client->close();
  cancel_log_observer();

  cancel_requests();

  change_state(&m_states.m_connecting);

  m_liveness_timer->expires_from_now(
      std::chrono::milliseconds(raft_liveness_timeout),
      [this, index, reconnect_attempts]() {
        reconnect(index, reconnect_attempts + 1);
      });

  connect_log_observer(index);
}

void Raft_replication_service::disconnect(std::function<void()> handler)
{
  DBUG_ASSERT(running_on_io_thread());
  if (m_current_state == &m_states.m_disconnected) {
    // Raft_replication_service::disconnect_mark_inconsistent() relies on the
    // handler to be called in this case! Don't remove.
    handler();
    return;
  }

  if (m_current_state == &m_states.m_disconnecting) {
    // A disconnect is already in progress. More than one caller requesting
    // disconnect is a legitimate flow, e.g. when error-vote eviction races
    // with the normal shutdown path. Chain the new handler onto the pending
    // one so that every caller is notified once the disconnect completes,
    // instead of attempting an illegal disconnecting -> disconnecting state
    // transition.
    raft::log_info() << "Disconnect already in progress";
    if (m_disconnect_handler)
    {
      auto prev_handler= std::move(m_disconnect_handler);
      m_disconnect_handler= [first= std::move(prev_handler),
                             next= std::move(handler)]() {
        first();
        next();
      };
    }
    else
    {
      m_disconnect_handler= std::move(handler);
    }
    return;
  }

  m_disconnect_delivered = false;
  raft::log_info() << "Disconnecting from the cluster";
  change_state(&m_states.m_disconnecting);



  // Set up timer for disconnect. If unregister_client does not complete
  // in time (e.g. leader stepped down concurrently), skip the client
  // unregister and proceed directly to server removal so the raft
  // configuration is cleaned up regardless.
  m_liveness_timer->cancel();
  m_liveness_timer->expires_from_now(std::chrono::seconds(5), [this]() {
    raft::log_info()
        << "Disconnect: unregister_client timed out, proceeding to "
           "remove_from_cluster";
    m_server->remove_from_cluster([this](auto ec, const std::string &message) {
      if (ec)
      {
        raft::log_warn() << "Disconnect: remove_from_cluster: " << message;
      }
      deliver_disconnected(m_last_applied_index);
    });
  });

  stop_session_keepalive_timer();
  unregister_client();
  m_disconnect_handler = std::move(handler);
}

void Raft_replication_service::persist_cc_event(
    const std::shared_ptr<const craft::CcEvent> &event) {
  m_grastate.write(m_grastate.read_node_id(), m_grastate.read_cluster_id(),
                   m_grastate.read_safe_to_bootstrap(), event->index(),
                   m_grastate.read_safe_to_recover());
}

void Raft_replication_service::become_connected(
    const std::shared_ptr<const craft::CertifiedEvent> &event)
{
  DBUG_ASSERT(m_liveness_timer->is_active());
  stop_liveness_timer();
  start_liveness_timer_for_connected();

  raft::log_info() << "Become connected, last applied index "
                  << m_last_applied_index << " first event index "
                  << event->index();
  /* Successful join normally means the state is again comparable with the
   * cluster, so the inconsistent state can be cleared. But if the node became
   * inconsistent in this process (the plugin flag is set) or the state file
   * still carries no valid cluster id, no SST has happened since and the
   * state must stay inconsistent. */
  bool inconsistent;
  {
    std::lock_guard<std::mutex> lock(m_last_committed_mutex);
    inconsistent= m_inconsistent;
  }
  if (inconsistent || m_grastate.read_cluster_id().is_nil())
  {
    raft::log_warn() << "Connected while inconsistent with the group, "
                        "state transfer is still required.";
  }
  else
  {
    m_handler->handle_inconsistency(m_handler->context, false);
  }
  /* As the first event can be either CcEvent or RequestEvent, the cluster
   * ID must be read from local grastate file. This ID is known to be correct
   * as it is checked in `register_admin()` when connecting the cluster.*/
  const auto view_id= raft_make_rrp_id(m_grastate.read_cluster_id());
  ssize_t own_index= 0;
  auto own_id= raft_make_rrp_id(m_own_id);
  rrp_member_t self{own_id, "unknown", "unknown"};
  auto cert_meta= get_cert_meta(*event);
  rrp_view_t view{RRP_VIEW_PRIMARY, view_id,   rrp_seqno_t(cert_meta.seqno),
                  {&self, 1},       own_index, rrp_seqno_t(event->index().get())};
  if (m_handler->handle_connected(m_handler->context,
                                  &view))
  {
    throw craft::RuntimeError("Failed to handle connected");
  }
  change_state(&m_states.m_connected);
}

void Raft_replication_service::pause_log_observer(
    Log_observer_pause_reason reason)
{
  DBUG_ASSERT(running_on_io_thread());
  const auto prev= m_log_observer_pause_reasons;
  m_log_observer_pause_reasons|= reason;
  if (!prev)
  {
    m_log_observer->pause();
  }
}

void Raft_replication_service::resume_log_observer(
    Log_observer_pause_reason reason)
{
  DBUG_ASSERT(running_on_io_thread());
  m_log_observer_pause_reasons&= ~static_cast<unsigned>(reason);
  if (!m_log_observer_pause_reasons)
  {
    m_log_observer->resume();
  }
}

void Raft_replication_service::charge_applied_event(craft::Index index,
                                                    size_t bytes)
{
  DBUG_ASSERT(running_on_io_thread());
  const auto limit= raft_applied_event_memory_limit;
  if (limit == 0)
  {
    /* Accounting disabled. */
    return;
  }

  m_applied_event_charges.push_back({index, bytes});
  m_applied_event_bytes+= bytes;
  raft_applied_event_memory_status.bytes= m_applied_event_bytes;
  raft_applied_event_memory_status.events= m_applied_event_charges.size();
  if (m_applied_event_bytes > raft_applied_event_memory_status.bytes_max)
  {
    raft_applied_event_memory_status.bytes_max= m_applied_event_bytes;
  }

  /* The check is deliberately made after the write set has been charged:
     a single write set may be larger than the whole budget, and refusing
     to deliver it would stall replication permanently. The budget is
     therefore a soft one, exceeded by at most one write set. */
  if (m_applied_event_bytes > limit &&
      !(m_log_observer_pause_reasons & PAUSE_MEMORY))
  {
    raft::log_info() << "Pausing event delivery, applied event memory "
                     << m_applied_event_bytes << " bytes in "
                     << m_applied_event_charges.size()
                     << " events exceeds raft_applied_event_memory_limit "
                     << limit;
    raft_applied_event_memory_status.paused= 1;
    ++raft_applied_event_memory_status.pauses;
    pause_log_observer(PAUSE_MEMORY);
  }
}

void Raft_replication_service::discharge_applied_events(craft::Index position)
{
  DBUG_ASSERT(running_on_io_thread());
  /* release_committed() may be called out of order and for positions which
     were never charged (locally originated write sets, view events). Pop
     every charge at or below position: commit order is total, so a charge
     below a committed position cannot be outstanding on the server any
     more. This also sweeps up charges whose event failed to apply and
     therefore never reached release_committed() on its own. */
  while (!m_applied_event_charges.empty() &&
         m_applied_event_charges.front().index <= position)
  {
    m_applied_event_bytes-= m_applied_event_charges.front().bytes;
    m_applied_event_charges.pop_front();
  }
  raft_applied_event_memory_status.bytes= m_applied_event_bytes;
  raft_applied_event_memory_status.events= m_applied_event_charges.size();

  /* Resume at half the budget to avoid pausing and resuming once per
     applied write set. */
  if ((m_log_observer_pause_reasons & PAUSE_MEMORY) &&
      m_applied_event_bytes <= raft_applied_event_memory_limit / 2)
  {
    raft::log_info() << "Resuming event delivery, applied event memory "
                     << m_applied_event_bytes << " bytes";
    raft_applied_event_memory_status.paused= 0;
    resume_log_observer(PAUSE_MEMORY);
  }
}

void Raft_replication_service::reset_applied_event_memory()
{
  /* Also reached via cancel_log_observer() from cleanup() from
     deliver_disconnected()'s post-stop() call from raft_run()'s crash
     cleanup -- see the comment in deliver_disconnected(). */
  DBUG_ASSERT(running_on_io_thread() || m_io_service.stopped());
  m_applied_event_charges.clear();
  m_applied_event_bytes= 0;
  raft_applied_event_memory_status.bytes= 0;
  raft_applied_event_memory_status.events= 0;
  raft_applied_event_memory_status.paused= 0;
}

void Raft_replication_service::cancel_log_observer()
{
  /* Also reached via cleanup() from deliver_disconnected()'s post-stop()
     call from raft_run()'s crash cleanup -- see the comment in
     deliver_disconnected(). */
  DBUG_ASSERT(running_on_io_thread() || m_io_service.stopped());
  m_log_observer->cancel();
  m_log_observer_pause_reasons= 0;
  reset_applied_event_memory();
}

void Raft_replication_service::connect_log_observer(craft::Index start_position)
{
  /* async_connect() below cancels the observer, which clears its paused
     flag. Drop the pause reasons to match, along with any charge which has
     not been discharged: delivery restarts from start_position, so the old
     charges can never be matched against a released position again. */
  m_log_observer_pause_reasons= 0;
  reset_applied_event_memory();

  m_log_observer->error_handler([this](auto ec, auto message) {
    /* Errors are just logged, and we rely on liveness timer to restart
    * if there is no progress. */
    raft::log_info() << "Log observer error: " << ec << ": " << message;
    cancel_log_observer();
  });
  m_log_observer->async_connect(
      make_local_address(), [this, start_position](auto ec) {
        if (ec)
        {
          return;
        }
        recover_and_register_client();
        m_log_observer->async_wait(
            start_position, [this](auto ec, auto event) {
              if (ec || !event)
              {
                return;
              }
              /* Reset liveness timer before handling the event. The final
                 configuration change will stop the timer, and resetting the
                 timer after that is not allowed. */
              m_liveness_timer->reset(
                  std::chrono::milliseconds(raft_liveness_timeout));
              apply_event(event);
            });
      });
}

void Raft_replication_service::recover_and_register_client()
{
  m_client->recover();
  craft::Client::SessionParams session_params{
      std::chrono::milliseconds(raft_eviction_timeout),  // session_timeout
      make_app_meta(m_node_name, m_incoming_address,
                    m_sst_listen_address.to_string()),  // app_meta
      craft::ClientInfo::Capabilities::result_reconstruction,  // capabilities
      m_own_id  // proximate_server
  };

  m_client->register_client(
      [this](auto status) {
        if (status != craft::Client::result_status::success)
        {
          CRAFT_RUNTIME_ERROR("Failed to register client: " << status);
        }
        RAFT_LOG_DEBUG_F("replication_service") << "Client registered";
        start_session_keepalive_timer();
      },
      session_params);
}

void Raft_replication_service::unregister_client()
{
  m_client->unregister_client([this](auto ec) {
    // Cancel the disconnect liveness timer: we got a result (success or
    // error) so the timer-driven remove_from_cluster path is no longer
    // needed. The timer may already be inactive (the disconnect path stops
    // it, or it fired), so guard with is_active() - cancel() asserts the
    // handler is set. Mirrors stop_liveness_timer().
    if (m_liveness_timer->is_active()) {
      m_liveness_timer->cancel();
    }
    if (ec) {
      CRAFT_RUNTIME_ERROR("Could not leave gracefully");
    }
    m_server->remove_from_cluster([this](auto ec, const std::string &message) {
      if (ec)
      {
        CRAFT_RUNTIME_ERROR("Could not remove server from cluster: "
                            << ec.message() << ": " << message);
      }
      deliver_disconnected(m_last_applied_index);
    });
  });
}

void Raft_replication_service::report_last_committed_seqno()
{
  craft::Buffer buf;
  craft::BufferOutputStream os{buf};
  mraft::write_helper<mraftp::ReadOrWriteSet>(os, [this](auto &root) {
    auto builder= root.initRead();
    builder.setKind(mraftp::ReadSet::Kind::KEEP_ALIVE);
    builder.setLastCommitted(
        m_handler->get_last_committed(m_handler->context));
  });
  m_client->read_request(buf, report_committed_index());
}

craft::Index Raft_replication_service::report_committed_index()
{
  m_last_reported_committed_index= m_last_committed_index;
  return m_last_committed_index;
}

void Raft_replication_service::start_liveness_timer_for_connected()
{
  m_liveness_timer->expires_from_now(
      std::chrono::milliseconds(raft_liveness_timeout), [this]() {
        raft::log_info() << "Liveness timer expired in "
                         << raft_liveness_timeout << "ms, reconnecting...";
        deliver_non_primary(m_last_applied_index, 0);
        reconnect(m_last_applied_index);
      });
}

void Raft_replication_service::stop_liveness_timer()
{
  raft::log_info() << "Stopping liveness timer";
  if (m_liveness_timer->is_active()) {
    m_liveness_timer->cancel();
  }
}

void Raft_replication_service::start_session_keepalive_timer()
{
  int const keepalive_interval= 3; // seconds
  RAFT_LOG_DEBUG_F("replication_service_keepalive")
      << "Starting session keepalive timer for " << keepalive_interval << "s";
  m_session_keepalive_timer->expires_from_now(
      std::chrono::seconds(keepalive_interval), [this]() {
        send_keepalive();
        m_session_keepalive_timer->reset(std::chrono::seconds(3));
      });
}

void Raft_replication_service::send_keepalive()
{
  RAFT_LOG_DEBUG_F("replication_service_keepalive") << "Sending keepalive";
  report_last_committed_seqno();
}

void Raft_replication_service::stop_session_keepalive_timer()
{
  RAFT_LOG_DEBUG_F("replication_service_keepalive") << "Stop session keepalive";
  if (m_session_keepalive_timer->is_active())
  {
    m_session_keepalive_timer->cancel();
  }
}

static rrp_member_t init_rrp_member(const craft::Id& id)
{
  rrp_member_t ret{raft_make_rrp_id(id), {'\0'}, {'\0'}};
  strncpy(ret.name, id.to_string().c_str(), RRP_MEMBER_NAME_LEN - 1);
  ret.name[RRP_MEMBER_NAME_LEN - 1] = '\0';
  return ret;
}

static void write_rrp_member_incoming(rrp_member_t* member, const char *str)
{
  strncpy(member->incoming_address, str, RRP_INCOMING_ADDRESS_LEN - 1);
  member->incoming_address[RRP_INCOMING_ADDRESS_LEN - 1]= '\0';
}

static rrp_member_t make_rrp_member(const craft::ClientInfo &info)
{
  rrp_member_t ret = init_rrp_member(info.id());
  const auto &app_meta= info.app_meta();
  if (!app_meta.empty())
  {
    handle_app_meta(app_meta, [&ret](auto reader) {
      if (reader.hasNodeName())
      {
        ::strncpy(ret.name, reader.getNodeName().cStr(), RRP_MEMBER_NAME_LEN);
        ret.name[RRP_MEMBER_NAME_LEN - 1] = '\0';
      }
      if (reader.hasIncomingAddress())
      {
        write_rrp_member_incoming(&ret, reader.getIncomingAddress().cStr());
      }
    });
  }
  return ret;
}


void Raft_replication_service::deliver_primary(
    const std::shared_ptr<const craft::CcEvent> &event)
{
  if (event->cert_result() != craft::Certifier::result::success)
  {
    return;
  }

  {
    // Primary configuration clears up voting state on the leader,
    // hence here we must do the same:
    // - clear observed vote results
    // - clear local votes
    // - resend non-trivial ones

    std::lock_guard<std::mutex> lock(m_last_committed_mutex);

    /* Note that not clearing PASSED vote results does not introduce
     * a leak. PASSED results are cleared either in release_committed()
     * or in submit_apply_error_vote()*/
    clear_non_passed_vote_results();

    auto local_votes_resend= m_local_votes;
    m_local_votes
        .clear(); // this will be refilled in submit_apply_error_vote()

    for (auto i= local_votes_resend.begin(); i != local_votes_resend.end();
         ++i)
    {
      auto const ae= i->second;
      if (ae->data.size != 0)
      {
        // non-trivial vote - need to resend
        submit_apply_error_vote(ae);
      }
    }
  }

  std::vector<rrp_member_t> members;
  m_own_prim_index= -1;
  ssize_t idx= 0;
  for (auto i= event->clients().begin(); i != event->clients().end(); ++i)
  {
    members.push_back(make_rrp_member(*i));
    if (i->id() == m_own_id && i->incarnation() == m_client->incarnation())
    {
      m_own_prim_index= idx;
    }
    ++idx;
  }
  DBUG_ASSERT(!event->cluster_meta().empty());
  auto view_id= read_cluster_id(event->cluster_meta());

  /* It's only safe to bootstrap if we were the last node in the cluster. */
  persist_safe_to_bootstrap((members.size() - (m_own_prim_index != -1)) == 0);
  auto cert_meta= get_cert_meta(*event);
  rrp_view_t view{RRP_VIEW_PRIMARY,
                  raft_make_rrp_id(view_id),
                  rrp_seqno_t(cert_meta.seqno),
                  {members.data(), members.size()},
                  m_own_prim_index,
                  rrp_seqno_t(event->index().get())};
  if (m_handler->handle_view(m_handler->context, &view))
  {
    throw craft::RuntimeError("Failed to handle view");
  }
}

void Raft_replication_service::deliver_non_primary(craft::Index index,
                                                  rrp_seqno_t seqno)
{
  DBUG_ASSERT(running_on_io_thread());
  RAFT_LOG_DEBUG_F("replication_service") << "Deliver non prim view";
  std::vector<rrp_member_t> members;
  rrp_member_t member= init_rrp_member(m_own_id);
  write_rrp_member_incoming(&member, m_incoming_address.c_str());
  members.push_back(member);

  persist_safe_to_bootstrap(false);
  m_own_prim_index= -1;
  rrp_view_t view{RRP_VIEW_NON_PRIMARY,
                  raft_make_rrp_id(m_grastate.read_cluster_id()),
                  seqno,
                  {members.data(), members.size()},
                  0,
                  int64_t(index.get())};
  if (m_handler->handle_view(m_handler->context, &view))
  {
    /* We give some slack in error/cleanup phases when the server
       side facilities may already have been torn down. */
    raft::log_warn() << "Ignoring handle view error on deliver non-prim";
  }
}

void Raft_replication_service::deliver_disconnected(craft::Index index)
{
  /* Also called directly from raft_run()'s post-exception cleanup, on the
     same thread that drove m_io_service but after io_service->run() has
     already returned and m_io_service.stop() has been called -- at that
     point running_on_io_thread() is false (run()'s dynamic extent has
     ended) even though no concurrent dispatch can be happening. */
  DBUG_ASSERT(running_on_io_thread() || m_io_service.stopped());
  if (m_disconnect_delivered)
  {
    return;
  }
  m_leader_tracker->update_cluster_addresses({});

  RAFT_LOG_DEBUG_F("replication_service") << "Deliver disconnected view";
  rrp_view_t view{RRP_VIEW_DISCONNECTED,
                  raft_make_rrp_id(m_grastate.read_cluster_id()),
                  rrp_seqno_t(0),
                  {nullptr, 0},
                  -1,
                  int64_t(index.get())};
  if (m_handler->handle_view(m_handler->context, &view))
  {
    /* We give some slack in error/cleanup phases when the server
       side facilities may already have been torn down. */
    raft::log_warn() << "Ignoring handle view error on deliver disconnected";
  }
  change_state(&m_states.m_disconnected);
  m_disconnect_delivered= true;
  if (m_disconnect_handler)
  {
    m_disconnect_handler();
    m_disconnect_handler= nullptr;
  }
  cleanup();
}

void Raft_replication_service::wakeup_waiters()
{
  while (!m_sync_wait_handlers.empty())
  {
    const auto& entry= m_sync_wait_handlers.front();
    if (entry.second.second > 0 && m_last_applied_index >= entry.second.second)
    {
      entry.second.first.handle(entry.second.first.ctx, 0, nullptr);
      m_sync_wait_handlers.pop_front();
    }
    else
    {
      break;
    }
  }
}

void Raft_replication_service::sync_wait(rrp_command_handler_t handler)
{
  DBUG_ASSERT(running_on_io_thread());
  /* Note that we handle read events in Paused state to allow sync wait
     for SHOW STATUS during RSU. */
  if (m_current_state != &m_states.m_primary &&
      m_current_state != &m_states.m_paused)
  {
    return handler.handle(handler.ctx, ECANCELED, nullptr);
  }
  craft::Buffer buf;
  craft::BufferOutputStream os{buf};
  mraft::write_helper<mraftp::ReadOrWriteSet>(os, [this](auto &root) {
    auto builder= root.initRead();
    builder.setKind(mraftp::ReadSet::Kind::SYNC_WAIT);
    builder.setLastCommitted(m_handler->get_last_committed(m_handler->context));
  });
  auto rpc_id= m_client->read_request(buf, report_committed_index());
  if (rpc_id.is_nil())
  {
    handler.handle(handler.ctx, 1, nullptr);
  }
  else
  {
    m_sync_wait_handlers.push_back(
      std::make_pair(rpc_id, std::make_pair(handler, 0)));
  }
}

void Raft_replication_service::submit_apply_error_vote(rrp_apply_error_t* const ae)
{
  DBUG_ASSERT(running_on_io_thread());
  ae->sender_id= raft_make_rrp_id(m_own_id);

  DBUG_ASSERT(!m_last_committed_mutex.try_lock());

  // First check pre-existing voting verdict
  {
    auto res_it= m_vote_results.find(ae->position);
    if (res_it != m_vote_results.end())
    {
      const auto& meta= res_it->second.meta;
      auto result= meta.vote_result;
      if (result == mraftp::VoteResult::PASSED)
      {
        // We already have a verdict for this event
        process_vote(ae->position, m_last_committed_index, ae->seqno,
                     meta, ae);
        m_vote_results.erase(res_it);
        return;
      }
    }
  }

  if (m_own_prim_index < 0)
  {
    // This voting round was initiated when this client was not part of the group.
    // If the round is not complete by the time this client joined the group
    // it shall be restarted and then this client shall participate.
    RAFT_LOG_DEBUG_F("replication_service")
        << "Skipping voting round which this client is not a member of. Vote: "
        << *ae;
    return;
  }

  bool const vote_is_trivial= 0 == ae->data.size;
  if (m_inconsistent)
  {
    // avoid sending extra votes when inconsitent -
    // the client is disconnecting already
    if (!vote_is_trivial)
    {
      // non-trivial votes originate from applier and must be handled by handler
      if (m_handler->handle_error_vote(m_handler->context, ae, RRP_VOTE_REJECTED,
                                       true))
      {
        CRAFT_RUNTIME_ERROR("Failed to handle error vote");
      }
    }
    return;
  }

  raft::log_info() << "Submitting error vote: " << *ae;
#ifndef NDEBUG
  static rrp_apply_error_t last_submitted= {{{0,},0},{{0,},0},0,0};
  DBUG_ASSERT(
      last_submitted.position != ae->position ||
      (last_submitted.data.size == ae->data.size &&
       !::memcmp(last_submitted.data.data, ae->data.data, ae->data.size)));
  last_submitted= *ae; // data member is allocated by the caller, it should
                       // survive repeated calls
#endif /* NDEBUG */
  auto rpc_id=
      m_client->request(build_error_vote_buffer(ae), report_committed_index());
  if (rpc_id.is_nil())
  {
    raft::log_warn() << "Failed to submit error vote: " << *ae;

    if (vote_is_trivial)
    {
      // This means that for whatever reason we could not participate
      // in error voting on event that we could successfully apply. Rather
      // than abort right away we can wait for the voting verdict.
      return;
    }

    if (m_current_state != &m_states.m_disconnecting &&
        m_current_state != &m_states.m_disconnected)
    {
      if (m_handler->handle_error_vote(m_handler->context, ae, RRP_VOTE_CANCELED,
                                       true))
      {
        CRAFT_RUNTIME_ERROR("Failed to handle error vote");
      }
    }
    else
    {
      raft::log_error()
          << "Can't get an error voting verdict for " << *ae
          << ": lost connection to leader. Assuming inconsistency.";
      disconnect_mark_inconsistent();
      if (m_handler->handle_error_vote(m_handler->context, ae, RRP_VOTE_REJECTED,
                                   true))
      {
        CRAFT_RUNTIME_ERROR("Failed to handle error vote");
      }
    }
  }
  else
  {
    m_local_votes[ae->position]= ae;
    RAFT_LOG_DEBUG_F("replication_service") << "Saved local vote: " << *m_local_votes[ae->position];
  }
}

void Raft_replication_service::certify(rrp_write_set_t *write_set,
                                       bool (*is_bf_aborted)(void *),
                                       void *ctx)
{
  DBUG_ASSERT(running_on_io_thread());
  /* For NBO_END, look up the if the corresponding NBO entry has already
   * been completed. */
  const Nbo_begin_meta *nbo_begin_meta= nullptr;
  if (write_set->kind == RRP_KIND_NBO_END)
  {
    auto it= m_nbo_map.find(write_set->nbo_begin_seqno);
    if (it == m_nbo_map.end())
    {
      std::ostringstream oss;
      oss << "NBO entry not found for seqno "
          << write_set->nbo_begin_seqno;
      throw craft::RuntimeError(oss.str());
    }
    /* If NBO has already completed, return result directly without
     * submitting request. This can happen if the NBO BEGIN was delivered
     * during catchup phase after joining, or if the node partitioned from the
     * cluster during NBO. */
    if (it->second.completed)
    {
      RAFT_LOG_DEBUG_F("replication_service")
          << "NBO END for already completed NBO: nbo_begin_seqno="
          << write_set->nbo_begin_seqno;
      write_set->cert_result= RRP_CERT_SUCCESS;
      write_set->cert_meta= it->second.end_meta;
      m_nbo_map.erase(it);
      /* The paused NBO is now fully resolved locally; the node is safe to
         recover again if this was the last open NBO. */
      update_grastate_for_nbo();
      if (m_handler->handle_write_set(m_handler->context, write_set, true))
      {
        throw craft::RuntimeError("Failed to handle NBO END for completed NBO");
      }
      /* Log observer was paused in handle_nbo_end_success() */
      raft::log_info() << "Resuming log observer after NBO END for completed "
                          "NBO: nbo_begin_seqno="
                       << write_set->nbo_begin_seqno;
      resume_log_observer(PAUSE_NBO);
      start_liveness_timer_for_connected();
      return;
    }
    nbo_begin_meta= &it->second.begin_meta;
  }

  /* We assign the last committed from current value of last
   * committed on server side to ensure monotonicity across all write sets
   * originated from this node.
   *
   * However, because of this we must check if the local transaction is bf
   * aborted. The current value of last committed may be ahead of
   * what the local THD saw before submitting the write set for certification,
   * so there is a brief time window during which the transaction might have
   * been aborted but we haven't detected it yet. If the transaction was
   * aborted during this window, we must cancel the certification to avoid
   * getting false success from certification because of too high
   * last_committed missing some write sets which were not applied yet
   * when this certification request was submitted.
   *
   * The following diagram depicts one possible race condition where an applier
   * manages to apply, BF abort and commit after the THD has submitted
   * a write set for cetification. Without a check if the THD has been
   * BF aborted, a write set with last_committed 4 would be submitted
   * which in turn could cause the write set with seqno 4 fall out of
   * certification range, resulting in success certification result
   * despite of possible conflict. In this situation the transaction
   * hosted by THD would be rolled back on this node, but the corresponding
   * write set would be applied on other nodes, resulting in data inconsistency.
   *
   * THD                     REPL             APPLIER
   * |                         |---- seqno 4 --->|
   * |-- last committed 3 ---->|                 |
   * |                         |                 |
   * |<---------------------------- BF abort-----|
   * | rollback                |                 |
   * |                         |<--- commit 4 ---|
   * |                         |
   * |                         | prepare write set for THD with last committed 4
   * |                         |
   */

  const craft::Buffer write_set_buffer= build_read_or_write_set_buffer(
      write_set, m_handler->get_last_committed(m_handler->context),
      nbo_begin_meta);

  if (is_bf_aborted && is_bf_aborted(ctx))
  {
    cancel_certify(write_set);
    return;
  }
  auto rpc_id= m_client->request(write_set_buffer, report_committed_index());
  if (rpc_id.is_nil())
  {
    cancel_certify(write_set);
  }
  else
  {
    m_local_requests.push_back(
        {rpc_id, write_set, std::chrono::steady_clock::now()});
    /* For NBO_END, store pending write set in NBO entry */
    if (write_set->kind == RRP_KIND_NBO_END)
    {
      auto it= m_nbo_map.find(write_set->nbo_begin_seqno);
      if (it == m_nbo_map.end())
      {
        std::ostringstream oss;
        oss << "NBO entry not found for seqno "
            << write_set->nbo_begin_seqno;
        throw craft::RuntimeError(oss.str());
      }
      if (it->second.pending_end_ws != nullptr)
      {
        std::ostringstream oss;
        oss << "Duplicate local NBO_END for nbo_begin_seqno "
            << write_set->nbo_begin_seqno;
        throw craft::RuntimeError(oss.str());
      }
      it->second.pending_end_ws= write_set;
      RAFT_LOG_DEBUG_F("replication_service")
          << "NBO END submitted: nbo_begin_seqno="
          << write_set->nbo_begin_seqno;
    }
  }
}

void Raft_replication_service::release_committed(int64_t position)
{
  DBUG_ASSERT(running_on_io_thread());

  /* Record apply latency for this position */
  {
    std::lock_guard<std::mutex> lock(raft_apply_latency_mutex);
    auto it= raft_apply_start_times.find(position);
    if (it != raft_apply_start_times.end())
    {
      const auto now= std::chrono::steady_clock::now();
      const auto latency= now - it->second;
      raft_apply_latency_tracker.record(latency, now);
      raft_apply_start_times.erase(it);
    }
  }

  /* The server is done with the write set payload of every event at or
     below this position, so the memory charged for them can be released. */
  discharge_applied_events(craft::Index(position));

  std::lock_guard<std::mutex> lock(m_last_committed_mutex);
  /* This method is called after commit is complete, outside of any
   * monitors and so can be invoked out of order for committed write sets.
   * Take the maximum to ensure that the m_last_committed_index is
   * monotonically increasing. Note that as commit is guaranteed to happen
   * in-order for wsrep, all the prior write sets below the position
   * have indeed committed, so this is safe. */
  m_last_committed_index=
      std::max(m_last_committed_index, craft::Index(position));

  if (!m_vote_results.empty())
  {
    for (auto i= m_vote_results.begin();
         i != m_vote_results.end() && i->first <= m_last_committed_index;)
    {
      if (m_inconsistent)
        /* if the node is inconsistent it should not be doing anything below */
        return;
      const auto &vote_position= i->first;
      const auto &meta= i->second.meta;
      const auto seqno= i->second.seqno;
      process_vote(vote_position, m_last_committed_index, seqno, meta,
                   nullptr);
      i= m_vote_results.erase(i);
    }
  }

  if (m_current_state != &m_states.m_connected &&
      m_current_state != &m_states.m_primary)
  {
    return;
  }

  /* Send keepalive to avoid triggering flow control on leader. */
  if ((m_last_committed_index - m_last_reported_committed_index.get()) >
      raft_flow_control_drift_limit / 10)
  {
    m_client->send_feedback(report_committed_index());
  }
}

void Raft_replication_service::cancel_certify(rrp_write_set_t *write_set)
{
  DBUG_ASSERT(running_on_io_thread());
  write_set->cert_result= RRP_CERT_CANCEL;
  const auto ret= m_handler->handle_write_set(m_handler->context, write_set,
                                              /* local */ true);
  if (ret)
  {
    raft::log_warn() << "Canceling write set completed with error " << ret;
  }
}

void Raft_replication_service::desync(rrp_command_handler_t handler)
{
  DBUG_ASSERT(running_on_io_thread());
  if ((m_current_state != &m_states.m_primary &&
       m_current_state != &m_states.m_paused) ||
      !m_desync_wait_handlers.empty()) {
    handler.handle(handler.ctx, ECANCELED, 0);
    return;
  }
  auto rpc_id = m_client->desync();
  if (rpc_id.is_nil()) {
    handler.handle(handler.ctx, ECANCELED, 0);
    return;
  }
  m_desync_wait_handlers.push_back(std::make_pair(rpc_id, handler));
}

void Raft_replication_service::resync(rrp_command_handler_t handler)
{
  DBUG_ASSERT(running_on_io_thread());
  if ((m_current_state != &m_states.m_primary &&
      m_current_state != &m_states.m_paused)  ||
      !m_desync_wait_handlers.empty()) {
    handler.handle(handler.ctx, ECANCELED, 0);
    return;
  }
  auto rpc_id = m_client->resync();
  if (rpc_id.is_nil()) {
    handler.handle(handler.ctx, ECANCELED, 0);
    return;
  }
  m_desync_wait_handlers.push_back(std::make_pair(rpc_id, handler));
}

void Raft_replication_service::pause(rrp_command_handler_t handler)
{
  DBUG_ASSERT(running_on_io_thread());
  handler.handle(handler.ctx, 0, nullptr);
  m_states.m_paused.m_state_to_return= m_current_state;
  change_state(&m_states.m_paused);
}

void Raft_replication_service::resume(rrp_command_handler_t handler)
{
  DBUG_ASSERT(running_on_io_thread());
  DBUG_ASSERT(m_current_state == &m_states.m_paused);
  DBUG_ASSERT(m_states.m_paused.m_state_to_return);
  handler.handle(handler.ctx, 0, nullptr);
  change_state(m_states.m_paused.m_state_to_return);
}

void Raft_replication_service::sst_sent(rrp_seqno_t seqno, int err)
{
  DBUG_ASSERT(running_on_io_thread());
  if (m_sst_request_handle)
  {
    std::ostringstream os;
    if (err == 0)
    {
      os << "SST completed at seqno: " << seqno;
      m_sst_request_handle->complete(os.str());
    }
    else
    {
      os << "SST failed at seqno: " << seqno << ", err: " << err;
      m_sst_request_handle->fail(os.str());
    }
    m_sst_request_handle= nullptr;
  }
  if (m_handler->handle_sync(m_handler->context))
  {
    CRAFT_RUNTIME_ERROR("Failed to sync after SST sent");
  }
}

boost::property_tree::ptree Raft_replication_service::as_ptree() const
{
  /* Also called directly from raft_run()'s post-exception cleanup, after
     m_io_service.stop() -- see the comment in deliver_disconnected(). */
  DBUG_ASSERT(running_on_io_thread() || m_io_service.stopped());
  boost::property_tree::ptree state;
  state.add_child("ios", m_io_service.as_ptree());
  state.add_child("client", m_client->as_ptree());
  return state;
}

void Raft_replication_service::on_result(const craft::RpcId &rpc_id,
                                        craft::ClientHandler::error_code ec,
                                        const craft::Buffer &)
{
  /* Direct responses from the leader are ignored for now, the certification
     results are read from the log. */
  if (ec != craft::ClientHandler::canceled)
  {
    return;
  }

  DBUG_ASSERT(0);

  /* Signal cancellation for local requests and sync waits. Note that
     some of the canceled requests may be keepalives, so there will be no
     matching local request or sync waiter. */
  auto request=
      std::find_if(m_local_requests.begin(), m_local_requests.end(),
                   [&rpc_id](const auto &val) {
                     return val.rpc_id == rpc_id;
                   });
  auto sync = std::find_if(m_sync_wait_handlers.begin(),
                           m_sync_wait_handlers.end(),
                           [&rpc_id](const auto& val) {
                             return val.first == rpc_id;
                           });
  if (request != m_local_requests.end())
  {
    auto write_set= request->write_set;
    m_local_requests.erase(request);
    write_set->cert_result= RRP_CERT_CANCEL;
    if (m_handler->handle_write_set(m_handler->context, write_set, true))
    {
      CRAFT_RUNTIME_ERROR("Handle write set failed");
    }
  }
  else if (sync != m_sync_wait_handlers.end())
  {
    sync->second.first.handle(sync->second.first.ctx, ECANCELED, nullptr);
    m_sync_wait_handlers.erase(sync);
  }
}

void Raft_replication_service::handle_read(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::ReadSet::Reader)
{
  const auto rpc_id= event->rpc_id();
  if (!(rpc_id.id() == m_own_id &&
        event->incarnation() == m_client->incarnation()))
  {
    /* Was not a read request originated by us. */
    return;
  }
  /* TODO: find_if() performs linear search. This is ok if we have
     very few sync waiters, but should prefer lower_bound() if there
     are many waiters. Also change the first entry to rpc_seqno. */
  auto it= std::find_if(
      m_sync_wait_handlers.begin(),
      m_sync_wait_handlers.end(),
      [&rpc_id](const auto &entry) { return (entry.first == rpc_id); });
  if (it != m_sync_wait_handlers.end())
  {
    it->second.second= event->index().get();
  }
}

void Raft_replication_service::handle_nbo_begin_success(
    rrp_write_set_t *write_set, craft::RpcSeqno rpc_seqno,
    craft::IncarnationId incarnation_id)
{
  /* Store NBO entry for later lookup by NBO_END */
  Nbo_entry entry;
  entry.begin_meta.client_id= write_set->cert_meta.id;
  entry.begin_meta.rpc_seqno= rpc_seqno.get();
  entry.begin_meta.incarnation= incarnation_id.get();
  entry.begin_meta.seqno= write_set->cert_meta.seqno;
  m_nbo_map[write_set->cert_meta.seqno]= entry;
  RAFT_LOG_DEBUG_F("replication_service")
      << "NBO BEGIN: seqno=" << write_set->cert_meta.seqno
      << " open_nbos=" << m_nbo_map.size();
  update_grastate_for_nbo();
}

void Raft_replication_service::handle_nbo_end_success(
    rrp_write_set_t *write_set, mraftp::NboEndData::Reader reader)
{
  /* Look up NBO BEGIN seqno from NboEndData */
  if (write_set->nbo_begin_seqno == 0)
  {
    if (reader.getBeginSeqno())
    {
      write_set->nbo_begin_seqno= reader.getBeginSeqno();
    }
    else
    {
      write_set->nbo_begin_seqno= lookup_nbo_begin_seqno(reader);
    }
  }
  /* Defence in depth: an NBO END whose NBO BEGIN cannot be resolved, or for
     which no NBO entry was ever tracked on this node, means we would apply the
     END's schema change without having seen its BEGIN. Applying it anyway would
     silently diverge this node from the rest of the group, so this must be a
     hard failure of the raft service thread - it cannot continue. This should
     be prevented upstream by never recovering in the middle of an open NBO
     (see update_grastate_for_nbo()); this is the last line of defence and fires
     in all build types (not only debug). */
  if (write_set->nbo_begin_seqno == 0)
  {
    CRAFT_RUNTIME_ERROR("NBO END with no resolvable NBO BEGIN: refusing to "
                        "apply to avoid group inconsistency");
  }
  auto it= m_nbo_map.find(write_set->nbo_begin_seqno);
  if (it == m_nbo_map.end())
  {
    CRAFT_RUNTIME_ERROR("NBO END for untracked NBO BEGIN seqno "
                        << write_set->nbo_begin_seqno
                        << ": refusing to apply to avoid group inconsistency");
  }

  RAFT_LOG_DEBUG_F("replication_service")
      << "NBO END: nbo_begin_seqno=" << write_set->nbo_begin_seqno
      << " pending_end_ws=" << (it->second.pending_end_ws ? "yes" : "no");

  auto *pending_ws= it->second.pending_end_ws;
  if (pending_ws != nullptr)
  {
    /* Copy certification metadata from delivered write set to pending. */
    pending_ws->cert_result= write_set->cert_result;
    pending_ws->cert_meta= write_set->cert_meta;
    /* Handle the pending write set, not the delivered one. */
    if (m_handler->handle_write_set(m_handler->context, pending_ws, true))
    {
      throw craft::RuntimeError("Failed to handle pending NBO END");
    }
    /* Remove NBO entry */
    m_nbo_map.erase(it);
  }
  else
  {
    /* No pending local NBO_END, mark entry as completed so that
       when local NBO_END is submitted, it can be handled directly. */
    it->second.completed= true;
    it->second.end_meta= write_set->cert_meta;
    RAFT_LOG_DEBUG_F("replication_service")
        << "NBO END: marked completed for nbo_begin_seqno="
        << write_set->nbo_begin_seqno;
    raft::log_info() << "Pausing log observer to wait NBO end completion";
    stop_liveness_timer();
    pause_log_observer(PAUSE_NBO);
  }

  /* The NBO is fully resolved locally once its entry is erased above (the
     pending-end branch). Refresh the safe-to-recover flag; in the pause branch
     the entry remains, so this is a no-op there. */
  update_grastate_for_nbo();
}

bool Raft_replication_service::handle_nbo_end_skip(
    rrp_write_set_t *write_set, mraftp::NboEndData::Reader reader, bool is_local)
{
  /* Look up NBO BEGIN seqno from NboEndData */
  if (write_set->nbo_begin_seqno == 0)
  {
    write_set->nbo_begin_seqno= reader.getBeginSeqno();
    if (write_set->nbo_begin_seqno == 0)
    {
      write_set->nbo_begin_seqno= lookup_nbo_begin_seqno(reader);
    }
  }
  /* For local NBO_END with SKIP, defer handle_write_set until final SUCCESS.
     The write_set was already stored in m_nbo_map.pending_end_ws at submission
     time in certify(). Remote write sets are handled immediately. */
  if (is_local)
  {
    RAFT_LOG_DEBUG_F("replication_service")
        << "NBO END SKIP: deferred for nbo_begin_seqno="
        << write_set->nbo_begin_seqno;
    return true; /* Deferred, caller should return early */
  }
  RAFT_LOG_DEBUG_F("replication_service")
      << "NBO END SKIP (remote): nbo_begin_seqno="
      << write_set->nbo_begin_seqno;
  return false; /* Not deferred, continue normal handling */
}

template<typename ReaderFunc, typename ProcessFunc>
bool Raft_replication_service::process_write_set_event(
    const std::shared_ptr<const craft::RequestEvent> &event,
    ReaderFunc read_remote_func,
    ProcessFunc process_func)
{
  rrp_write_set_t remote_write_set;
  rrp_write_set_t *write_set= nullptr;
  const auto &rpc_id= event->rpc_id();
  auto is_local= false;

  if (!m_local_requests.empty() &&
      rpc_id == m_local_requests.front().rpc_id)
  {
    is_local= true;
    const auto &local_req= m_local_requests.front();
    write_set= local_req.write_set;
    /* Record write set replication latency */
    const auto now= std::chrono::steady_clock::now();
    const auto latency= now - local_req.submit_time;
    {
      std::lock_guard<std::mutex> lock(raft_local_write_set_latency_mutex);
      raft_local_write_set_latency_tracker.record(latency, now);
    }
    m_local_requests.pop_front();
  }
  else
  {
    read_remote_func(&remote_write_set);
    write_set= &remote_write_set;
  }

  DBUG_ASSERT(write_set);
  write_set->cert_result= make_rrp_cert_result(event->cert_result());
  if (write_set->cert_result == RRP_CERT_SUCCESS ||
      write_set->cert_result == RRP_CERT_SKIP)
  {
    const auto cluster_id= m_grastate.read_cluster_id();
    DBUG_ASSERT(!cluster_id.is_nil());
    write_set->cert_meta= make_rrp_cert_meta(
        *event, raft_make_rrp_id(cluster_id), get_cert_meta(*event),
        event->incarnation());
  }
  else if (event->is_certified())
  {
    record_cert_failure(*event);
  }

  /* Call custom processing function, return true if it handled early return */
  if (process_func(write_set, is_local))
    return true;

  /* Record apply start time for latency tracking */
  const auto index= event->index().get();
  {
    std::lock_guard<std::mutex> lock(raft_apply_latency_mutex);
    raft_apply_start_times.insert({index, std::chrono::steady_clock::now()});
  }

  /* Payload of remote write sets which the server is going to queue for
     applying. Only successfully certified write sets are queued (see
     Wsrep_provider_raft::handle_write_set()); the rest are completed within
     the handle_write_set() call below. Locally originated write sets carry a
     server owned payload and are bounded by the number of client
     connections, so they are not accounted for. Read before the call: the
     write set may be freed by the server while handling it. */
  const size_t charge_bytes=
      (!is_local && write_set->cert_result == RRP_CERT_SUCCESS)
          ? write_set->data.size
          : 0;

  if (m_handler->handle_write_set(m_handler->context, write_set, is_local))
  {
    throw craft::RuntimeError("Failed to handle write set");
  }

  if (charge_bytes > 0)
  {
    charge_applied_event(event->index(), charge_bytes);
  }
  return false;
}

void Raft_replication_service::handle_write(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::WriteSet::Reader reader)
{
  process_write_set_event(event,
      [&reader](rrp_write_set_t *ws) {
        read_write_set(reader, ws);
      },
      [](rrp_write_set_t *, bool) { return false; });
}

void Raft_replication_service::handle_nbo_begin(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::NboBeginData::Reader reader)
{
  process_write_set_event(event,
      [&reader](rrp_write_set_t *ws) {
        /* Remote NBO BEGIN - create a minimal write set for tracking */
        memset(ws, 0, sizeof(*ws));
        ws->kind= RRP_KIND_NBO_BEGIN;
        if (reader.hasData())
        {
          ws->data.data= reader.getData().begin();
          ws->data.size= reader.getData().size();
        }
      },
      [this, &event](rrp_write_set_t *ws, bool) {
        DBUG_ASSERT(ws->kind == RRP_KIND_NBO_BEGIN);
        /* Track NBO BEGIN for state persistence and SST donation blocking */
        if (ws->cert_result == RRP_CERT_SUCCESS)
        {
          handle_nbo_begin_success(ws, event->rpc_id().seqno(),
                                   event->incarnation());
        }
        return false;
      });
}

void Raft_replication_service::handle_nbo_end(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::NboEndData::Reader reader)
{
  process_write_set_event(event,
      [](rrp_write_set_t *ws) {
        /* Remote NBO END - create a minimal write set for tracking */
        memset(ws, 0, sizeof(*ws));
        ws->kind= RRP_KIND_NBO_END;
      },
      [this, &reader](rrp_write_set_t *ws, bool is_local) {
        DBUG_ASSERT(ws->kind == RRP_KIND_NBO_END);
        /* Track NBO END for state persistence and SST donation blocking */
        if (ws->cert_result == RRP_CERT_SUCCESS)
        {
          handle_nbo_end_success(ws, reader);
          return true;
        }
        else if (ws->cert_result == RRP_CERT_SKIP)
        {
          if (handle_nbo_end_skip(ws, reader, is_local))
            return true;
        }
        return false;
      });
}

void Raft_replication_service::handle_xa_commit(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::XaData::Reader reader)
{
  process_write_set_event(event,
      [&reader](rrp_write_set_t *ws) {
        read_xa_commit(reader, ws);
      },
      [](rrp_write_set_t *, bool) { return false; });
}

void Raft_replication_service::handle_xa_rollback(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::XaData::Reader reader)
{
  process_write_set_event(event,
      [&reader](rrp_write_set_t *ws) {
        read_xa_rollback(reader, ws);
      },
      [](rrp_write_set_t *, bool) { return false; });
}

void Raft_replication_service::handle_consistency(rrp_apply_error_t &local_vote)
{
  m_local_votes.erase(local_vote.position);
  raft::log_info() << "Forgetting local vote " << local_vote;

  if (local_vote.data.size != 0)
  {
    raft::log_info() << "Local error " << local_vote
                    << " is consistent with group. Continue.";

    // Non-trivial vote - handle in the sending thread
    if (m_handler->handle_error_vote(m_handler->context, &local_vote,
                                 RRP_VOTE_PASSED, true))
    {
      CRAFT_RUNTIME_ERROR("Failed to handle error vote");
    }
  }
  else
  {
    // Trivial vote originates from the parent method.
    delete &local_vote;
  }
}

void Raft_replication_service::handle_inconsistency(
    const mraft::VoteResult& meta, rrp_apply_error_t& local_vote)
{
  std::ostringstream err_msg;
  err_msg << "Inconsistent with group. My vote is: ";
  if (local_vote.data.size > 0)
    err_msg << local_vote;
  else
    err_msg << "<trivial>";
  err_msg << ". Leader verdict is: ";
  if (meta.winning_vote.size() > 0)
    err_msg << mraft::vote_to_string(meta.winning_vote);
  else
    err_msg << "<trivial>";
  err_msg << ": " << meta.vote_result;
  raft::log_error() << err_msg.str();

  m_local_votes.erase(local_vote.position); // should not be accessible any more
  raft::log_info() << "Forgetting local vote " << local_vote;

  if (local_vote.data.size != 0)
  {
    // Non-trivial vote - handle in the sending thread
    if (m_handler->handle_error_vote(m_handler->context, &local_vote,
                                 RRP_VOTE_REJECTED, true))
    {
      CRAFT_RUNTIME_ERROR("Failed to handle error vote");
    }
  }
  else
  {
    // Trivial vote originates from the parent method.
    delete &local_vote;
  }

  disconnect_mark_inconsistent();
}

static rrp_apply_error_t *new_trivial_vote(const craft::Id &own_id,
                                           const craft::Index &position,
                                           mraft::Seqno seqno)
{
  DBUG_ASSERT(position > 0);
  DBUG_ASSERT(seqno > 0);
  auto ret= new rrp_apply_error_t;
  ret->data= {nullptr, 0};
  ret->sender_id= raft_make_rrp_id(own_id);
  ret->position= position.get();
  ret->seqno= seqno.get();
  return ret;
}

void Raft_replication_service::process_vote(
    const craft::Index &position,
    const craft::Index &last_committed_index,
    mraft::Seqno const seqno,
    const mraft::VoteResult &meta,
    rrp_apply_error_t *local_vote)
{
  DBUG_ASSERT(!m_last_committed_mutex.try_lock());

  RAFT_LOG_DEBUG_F("replication_service")
      << "process_vote(pos: " << position << ", " << meta.vote_result << "("
      << mraft::vote_to_string(meta.winning_vote) << ")";
  if (local_vote)
  {
    RAFT_LOG_DEBUG_F("replication_service") << "local_vote: " << *local_vote;
  }
  else
  {
    RAFT_LOG_DEBUG_F("replication_service") << "local_vote: <nil>";
    RAFT_LOG_DEBUG_F("replication_service")
        << "last_applied_index: " << last_committed_index;
  }

  // We should get into this method only after
  // a) we have successfully applied this event and advanced
  //    last_applied_index
  // b) we failed to apply the event and sent a local
  //    vote for that index
  DBUG_ASSERT(last_committed_index >= position || local_vote);

  switch (meta.vote_result)
  {
  case mraftp::VoteResult::PASSED:
    if (local_vote)
    {
      // Must compare my vote with a vote that won
      const std::byte* const data= static_cast<const std::byte*>(local_vote->data.data);
      std::vector<std::byte> const my_vote_id(data, data + local_vote->data.size);
      if (!(meta.winning_vote == my_vote_id))
      {
        handle_inconsistency(meta, *local_vote);
      }
      else
      {
        handle_consistency(*local_vote);
      }
    }
    else
    {
      DBUG_ASSERT(last_committed_index >= position);

      if (last_committed_index >= position)
      {
        if (meta.winning_vote.size() > 0)
        {
          // We didn't have issues applying this event, which is inconsistent
          // with group
          local_vote= new_trivial_vote(m_own_id, position, seqno);
          handle_inconsistency(meta, *local_vote);
        }

        raft::log_info() << "Ignoring outdated apply error vote: "
                        << "pos: " << position << ", " << meta.vote_result
                        << ", my position: " << last_committed_index;
      }
    }
    return;
  case mraftp::VoteResult::IGNORED:
    if (local_vote)
    {
      /* Catching up node failed in applying. Because there were no votes
       * with VoteResult::PASSED between SST position and this one (it would
       * have been found in submit_apply_error_vote()), the only conclusion
       * is that the joiner is inconsistent with group. */
      handle_inconsistency(meta, *local_vote);
    }
    else
    {
      DBUG_ASSERT(last_committed_index >= position);
      /* This is a voting result for a catching-up node, ignore */
      raft::log_info() << "Ignoring outdated apply error vote: "
                      << "pos: " << position << ", " << meta.vote_result
                      << ", my position: " << last_committed_index;
    }
    return;
  case mraftp::VoteResult::CANCELED:
    // Voting was canceled.
    if (local_vote)
    {
      if (local_vote->data.size != 0)
      {
        // My vote was non-trivial so must resubmit
        submit_apply_error_vote(local_vote);
      }
      else
      {
        // Trivial vote originates from this method.
        m_local_votes.erase(local_vote->position);
        raft::log_info() << "Voting round canceled, forgetting local vote "
                        << *local_vote;
        delete local_vote;
      }
    }
    return;
  case mraftp::VoteResult::NONE:
    // Error voting is ongoing
    if (!local_vote)
    {
      DBUG_ASSERT(last_committed_index >= position);

      // I have not voted yet, so must vote. And since I have not voted
      // I had no issues applying that event. My vote is trivial.
      auto my_err= new_trivial_vote(m_own_id, position, seqno);
      submit_apply_error_vote(my_err);
    }
    else
    {
      // I have voted already, wait for the decisive verdict
    }
    return;
  }
  std::ostringstream oss;
  oss << "Unexpected vote result: " << int(meta.vote_result) << " ("
      << meta.vote_result << ") for '"
      << mraft::vote_to_string(meta.winning_vote) << "', " << position;
  throw craft::RuntimeError(oss.str());
}

void Raft_replication_service::clear_non_passed_vote_results()
{
  DBUG_ASSERT(!m_last_committed_mutex.try_lock());

  RAFT_LOG_DEBUG_F("replication_service") << "Clearing non passed votes";
  for (auto it = m_vote_results.begin(); it != m_vote_results.end();)
  {
    if (it->second.meta.vote_result != mraftp::VoteResult::PASSED)
    {
      it = m_vote_results.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

/** Return true if we received someting new from the leader */
bool Raft_replication_service::update_vote_result(
    const craft::Index& position,
    const mraft::VoteResult& meta,
    mraft::Seqno seqno)
{
  DBUG_ASSERT(!m_last_committed_mutex.try_lock());

  // if we are inconsistent, our vote is worth nothing
  if (m_inconsistent)
    return false;

  auto current= m_vote_results.find(position);
  if (current != m_vote_results.end())
  {
    const auto &current_meta= current->second.meta;
    if (mraftp::VoteResult::PASSED == current_meta.vote_result)
    {
      // We have already processed the final verdict
      return false;
    }
    if (mraftp::VoteResult::CANCELED == meta.vote_result)
    {
      // This voting round has been canceled, cleanup m_vote_results
      RAFT_LOG_DEBUG_F("replication_service")
          << "Voting round canceled, forgetting local vote at "
          << position;
      m_vote_results.erase(current);
    }
    if (mraftp::VoteResult::PASSED != meta.vote_result)
    {
      // We already know that the voting is ongoing,
      // this vote does not add any new information
      return false;
    }
  }

  if (mraftp::VoteResult::CANCELED != meta.vote_result)
    try
    {
      RAFT_LOG_DEBUG_F("replication_service")
          << "recording result: " << position << ", " << meta.vote_result;
      m_vote_results[position]= {meta, seqno};
    }
    catch (std::exception &e)
    {
      raft::log_error() << "Failed to save error vote result: " << e.what();
      throw;
    }

  return true;
}

void Raft_replication_service::handle_vote(
    const std::shared_ptr<const craft::RequestEvent> &event,
    mraftp::ErrorVote::Reader reader)
{
  rrp_apply_error_t apply_error;
  read_error_vote(reader, &apply_error);
  craft::Index const position= apply_error.position;

  auto vote_result= get_vote_result(*event);
  auto const result= vote_result.vote_result;

  std::lock_guard<std::mutex> lock(m_last_committed_mutex);

  auto const local_vote_it= m_local_votes.find(position);

  bool const process= update_vote_result(position, vote_result, reader.getSeqno());
  RAFT_LOG_DEBUG_F("replication_service")
      << "update_vote_result(" << position << ", " << result << ") returned "
      << process;
  if (position > m_last_committed_index &&
      local_vote_it == m_local_votes.end())
  {
    // The node has not processed this event yet, save the vote to handle it in
    // apply_event() when m_last_applied_index is advanced past position OR
    // we encounter a problem at the same position in the applier thread
    return;
  }

  RAFT_LOG_DEBUG_F("replication_service")
      << "looking for position " << position << " in m_local_votes";
  for (auto i= m_local_votes.begin(); i != m_local_votes.end(); ++i)
  {
    RAFT_LOG_DEBUG_F("replication_service")
        << "\t{ " << i->first << ", " << *i->second << " }";
  }
  auto local_vote=
        local_vote_it == m_local_votes.end() ? nullptr : local_vote_it->second;
  if (process)
  {
    process_vote(position, m_last_committed_index, apply_error.seqno,
                 vote_result, local_vote);
    m_vote_results.erase(position);
  }
}

void Raft_replication_service::handle_desync_resync(
  const craft::ClientConfigEvent& event, int desync_count)
{
  auto it= m_desync_wait_handlers.begin();
  if (it == m_desync_wait_handlers.end())
  {
    raft::log_warn() << "No desync/resync wait handlers registered";
    return;
  }
  if (it->first != event.rpc_id())
  {
    raft::log_warn() << "Desync/resync wait handler rpc_id " << it->first
                    << " does not match to event " << event.rpc_id();
    return;
  }
  it->second.handle(it->second.ctx, 0, &desync_count);
  m_desync_wait_handlers.pop_front();
}

void Raft_replication_service::become_primary(
    const std::shared_ptr<const craft::CcEvent> &event)
{
  change_state(&m_states.m_primary);
}

void Raft_replication_service::deliver_non_primary(
    const std::shared_ptr<const craft::CcEvent> &event)
{
  auto cert_meta= get_cert_meta(*event);
  deliver_non_primary(m_last_applied_index, 0);
}

void Raft_replication_service::deliver_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  Client_config_handler handler{*this, event};
  event->handle(handler);
}

void Raft_replication_service::deliver_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  mraft::handle_helper<mraftp::ReadOrWriteSet>(
      event->request(), [this, &event](auto root) {
        switch (root.which())
        {
        case mraftp::ReadOrWriteSet::READ:
          handle_read(event, root.getRead());
          break;
        case mraftp::ReadOrWriteSet::WRITE:
          handle_write(event, root.getWrite());
          break;
        case mraftp::ReadOrWriteSet::VOTE:
          handle_vote(event, root.getVote());
          break;
        case mraftp::ReadOrWriteSet::NBO_BEGIN:
          handle_nbo_begin(event, root.getNboBegin());
          break;
        case mraftp::ReadOrWriteSet::NBO_END:
          handle_nbo_end(event, root.getNboEnd());
          break;
        case mraftp::ReadOrWriteSet::XA_COMMIT:
          handle_xa_commit(event, root.getXaCommit());
          break;
        case mraftp::ReadOrWriteSet::XA_ROLLBACK:
          handle_xa_rollback(event, root.getXaRollback());
          break;
        case mraftp::ReadOrWriteSet::UNKNOWN:
          // Ignore
          break;
        }
      });
}

void Raft_replication_service::apply_event(
    const std::shared_ptr<const craft::Event> &event)
{
  if (event->type() == craft::Event::type::request &&
      event->rpc_id().id() == m_own_id)
  {
    m_client->deliver_result(event->rpc_id().id(),
                             event->cast_to<craft::RequestEvent>());
  }
  else if (event->type() == craft::Event::type::cc)
  {
    /* Include make_local_address() so the LeaderTracker is the sole
     * maintainer of cluster addresses and reconnects the local Unix
     * socket too after a transient partition. */
    std::vector<craft::Address> addrs { make_local_address() };
    for (const auto &server : event->cast_to<craft::CcEvent>().servers())
    {
      addrs.push_back(server.address());
    }
    m_leader_tracker->update_cluster_addresses(addrs);
  }

  event->accept(*m_event_visitor);
  raft_status.current_log_index= event->index().get();
  m_last_applied_index= event->index().get();
  wakeup_waiters();
}

void Raft_replication_service::become_synced()
{
  if (m_handler->handle_sync(m_handler->context))
  {
    CRAFT_RUNTIME_ERROR("Handle sync failed");
  }
}

void Raft_replication_service::handle_sst_request(
    const std::shared_ptr<mraft::SstRequestHandle> &handle)
{
  raft::log_info() << "Got SST request";
  std::string error_str;
  if (!can_donate_sst(error_str))
  {
    std::ostringstream os;
    os << "Can't donate SST: " << error_str;
    handle->decline(os.str());
    return;
  }

  const auto method= handle->method();
  const auto receive_address= handle->receive_address();
  if (m_handler->handle_sst_request(m_handler->context, method.c_str(),
                                    receive_address.c_str()))
  {
    handle->decline("Failed to donate SST");
    /* start_sst() may have transitioned the server s_synced -> s_donor ->
       s_joined before failing (e.g. bad remote auth string). Re-queue
       handle_sync() so on_sync() advances it back to s_synced; without
       this the node refuses all subsequent SST requests indefinitely. */
    if (m_handler->handle_sync(m_handler->context))
    {
      CRAFT_RUNTIME_ERROR("Failed to sync after SST donation failure");
    }
    return;
  }
  m_sst_request_handle= handle;
}

bool Raft_replication_service::can_donate_sst(std::string& error_str) const
{
  if (m_current_state != &m_states.m_primary) {
    error_str = "Not in primary component";
    return false;
  }
  if (m_sst_request_handle) {
    error_str= "Already in progress";
    return false;
  }
  if (!m_nbo_map.empty()) {
    error_str= "NBO operations in progress";
    return false;
  }
  return true;
}

int64_t Raft_replication_service::lookup_nbo_begin_seqno(
    const mraftp::NboEndData::Reader &reader)
{
  auto client_id= craft::read_id(reader.getBeginClientId());
  int64_t rpc_seqno= reader.getBeginRpcId();
  unsigned long long incarnation= reader.getBeginIncarnation();

  for (const auto &entry : m_nbo_map)
  {
    const auto &meta= entry.second.begin_meta;
    if (meta.rpc_seqno == rpc_seqno &&
        meta.incarnation == incarnation &&
        meta.client_id.size == client_id.data_size() &&
        memcmp(meta.client_id.data, client_id.data(),
               meta.client_id.size) == 0)
    {
      return entry.first;
    }
  }
  return 0;
}

void Raft_replication_service::update_grastate_for_nbo()
{
  /* Update grastate safe_to_recover flag. A node must not recover from its
     local log while any NBO is still open *on this node*, otherwise local
     recovery can resume at a checkpoint in the middle of the NBO and apply an
     NBO END with no tracked BEGIN.

     m_nbo_map holds an entry from NBO BEGIN until the NBO is fully resolved
     locally - the entry is erased only at true completion, i.e. after this node
     has applied its own NBO END, not merely seen the remote one. So an empty
     map is the correct "safe to recover" condition: it stays non-empty through
     the window where the node is paused waiting for its local NBO END, which is
     exactly when a crash must force SST rather than local recovery. */
  const bool safe_to_recover= m_nbo_map.empty();
  if (m_grastate.read_safe_to_recover() != safe_to_recover)
  {
    m_grastate.write(m_grastate.read_node_id(), m_grastate.read_cluster_id(),
                     m_grastate.read_safe_to_bootstrap(),
                     m_grastate.read_last_event_index(), safe_to_recover);
    RAFT_LOG_DEBUG_F("replication_service")
        << "Updated grastate safe_to_recover=" << safe_to_recover
        << " open_nbos=" << m_nbo_map.size();
  }
}

void Raft_replication_service::cancel_requests()
{
  for (auto h : m_sync_wait_handlers) {
    h.second.first.handle(h.second.first.ctx, ECANCELED, nullptr);
  }
  m_sync_wait_handlers.clear();

  for (auto h : m_desync_wait_handlers) {
    h.second.handle(h.second.ctx, ECANCELED, nullptr);
  }
  m_desync_wait_handlers.clear();

  for (auto &r : m_local_requests) {
    auto write_set= r.write_set;
    write_set->cert_result= RRP_CERT_CANCEL;
    if (m_handler->handle_write_set(m_handler->context, write_set, true))
    {
      CRAFT_RUNTIME_ERROR("Handle write set failed");
    }
  }
  m_local_requests.clear();

  /* Clear pending NBO END write sets as they are no longer valid */
  for (auto &nbo : m_nbo_map)
  {
    nbo.second.pending_end_ws= nullptr;
  }

  /* Any error vote still awaiting a verdict cannot be resolved any more:
   * leaving the group (disconnect/reconnect) cuts off the replicated
   * vote-result stream, so process_vote() will never run for it. Without
   * this, a non-trivial vote's sending thread stays blocked forever in
   * Wsrep_apply_error::wait_result(), which in turn prevents the applier
   * from ever reaching the final/closed event and hangs the shutdown. */
  {
    std::lock_guard<std::mutex> lock(m_last_committed_mutex);
    for (auto &entry : m_local_votes)
    {
      auto *const local_vote= entry.second;
      if (local_vote->data.size != 0)
      {
        // Non-trivial vote - handled in the sending thread, which owns it.
        if (m_handler->handle_error_vote(m_handler->context, local_vote,
                                         RRP_VOTE_REJECTED, true))
        {
          CRAFT_RUNTIME_ERROR("Failed to handle error vote");
        }
      }
      else
      {
        // Trivial vote originates from this service, we own it.
        delete local_vote;
      }
    }
    m_local_votes.clear();
  }
}

void Raft_replication_service::cleanup()
{
  if (!m_initialized)
  {
    return;
  }
  stop_liveness_timer();
  m_client->close();
  cancel_log_observer();
  m_io_service.cluster_disconnect();
  m_server->stop([](auto ec, const std::string &message) {
    if (ec) {
      craft::log_warn() << "Error stopping server: " << ec.message() << ": " << message;
    }
  });
  cancel_requests();
}

void Raft_replication_service::change_state(Raft_state *next_state)
{
  RAFT_LOG_DEBUG_F("replication_service")
      << "Plugin state change " << m_current_state->name() << " -> "
      << next_state->name();
  /*
    Service state machine:

    [disconnected] ----> [connecting] -> [connected] -> [primary] <-> [paused]
        ^                     |               |             |
        |---[disconnecting] <-------------------------------


     Thrown exception moves the state directly to disconnected.
   */
  // clang-format off
  const std::map<std::string, std::set<std::string>> allowed= {
      {"disconnected",  {"disconnected", "connecting", "paused"}      },
      {"connecting",    {"disconnected", "disconnecting", "connected", "paused"}},
      {"connected",     {"disconnected", "disconnecting", "paused",
        "primary"}                                                    },
      {"primary",       {"disconnected", "disconnecting", "paused"}   },
      {"paused",        {"disconnected", "connecting", "connected", "primary", "disconnecting" }      },
      {"disconnecting", {"disconnected", "paused"}                    }
  };
  // clang-format on

  const auto from_it= allowed.find(m_current_state->name());
  if (from_it == allowed.end())
  {
    CRAFT_RUNTIME_ERROR("Unknown state: " << m_current_state->name());
  }
  const auto to_it= from_it->second.find(next_state->name());
  if (to_it == from_it->second.end())
  {
    CRAFT_RUNTIME_ERROR("Unknown state transition: " << m_current_state->name()
                                                     << " -> "
                                                     << next_state->name());
  }
  /* Set up the new state first. The tear down of the previous state may
     need to use the new state. */
  if (next_state) {
    next_state->set_up();
  }
  auto prev_state= m_current_state;
  m_current_state= next_state;
  if (prev_state) {
    prev_state->tear_down();
  }
}

/* */
namespace
{
craft::ClusterIoServiceParams io_service_params{
    3. /* Tcp connection timeout */};
craft::RpcReader rpc_reader;
std::unique_ptr<craft::ClusterIoService> io_service;
std::unique_ptr<Raft_replication_service> replication_service;

class Raft_active_guard
{
public:
  Raft_active_guard() { m_active= true; }

  ~Raft_active_guard()
  {
    std::unique_lock<std::mutex> lock{m_mutex};
    m_active= false;
    m_cond.notify_all();
  }

  static void wait_until_inactive()
  {
    std::unique_lock<std::mutex> lock{m_mutex};
    while (m_active)
    {
      m_cond.wait(lock);
    }
  }

private:
  static std::mutex m_mutex;
  static std::condition_variable m_cond;
  static bool m_active;
};

std::mutex Raft_active_guard::m_mutex{};
std::condition_variable Raft_active_guard::m_cond{};
bool Raft_active_guard::m_active{false};

void logger_fn(int level, const std::string &str)
{
  using logger= craft::Logger;
  rrp_log_level_t rrp_level= RRP_LOG_LEVEL_MAX;
  switch (level)
  {
  case logger::debug:
    rrp_level= RRP_LOG_DEBUG;
    break;
  case logger::info:
    rrp_level= RRP_LOG_INFO;
    break;
  case logger::warn:
    rrp_level= RRP_LOG_WARN;
    break;
  case logger::error:
    rrp_level= RRP_LOG_ERROR;
    break;
  }
  if (rrp_level <= raft_log_level)
  {
    server_handlers->log_message(rrp_level, str.c_str());
  }
}
} // namespace

void update_var_log_level(MYSQL_THD, struct st_mysql_sys_var *,
                          void *, const void*);

void raft_get_node_id(char *buf, size_t len)
{
  if (!buf || len == 0)
  {
    return;
  }

  buf[0]= '\0';

  if (!replication_service)
  {
    return;
  }

  const std::string node_id= replication_service->node_id_string();
  if (!node_id.empty())
  {
    strncpy(buf, node_id.c_str(), len - 1);
    buf[len - 1]= '\0';
  }
}

void raft_get_segment_id(char *buf, size_t len)
{
  if (!buf || len == 0)
  {
    return;
  }

  buf[0]= '\0';

  if (!replication_service)
  {
    return;
  }

  const std::string segment_id= replication_service->segment_id_string();
  if (!segment_id.empty())
  {
    strncpy(buf, segment_id.c_str(), len - 1);
    buf[len - 1]= '\0';
  }
}

std::string raft_get_plugin_status_json()
{
  craft::Ptree state;
  if (io_service)
  {
    /* Raft_replication_service::as_ptree() and ClusterIoService::as_ptree()
     * read internal state without locking and must be executed in the IO
     * thread context. Dispatch via post() and wait for completion. */
    struct ptree_context
    {
      std::mutex mutex{};
      std::condition_variable cond{};
      craft::Ptree ptree{};
      bool done{false};
    };
    auto ctx= std::make_shared<ptree_context>();
    if (io_service->post([ctx](const craft::error_code &ec) {
          std::lock_guard<std::mutex> lock{ctx->mutex};
          if (!ec)
          {
            if (replication_service)
            {
              ctx->ptree= replication_service->as_ptree();
            }
            else
            {
              ctx->ptree.add_child("ios", io_service->as_ptree());
            }
          }
          ctx->done= true;
          ctx->cond.notify_one();
        }))
    {
      std::unique_lock<std::mutex> lock{ctx->mutex};
      while (!ctx->done)
      {
        ctx->cond.wait(lock);
      }
      auto ios_child= ctx->ptree.get_child_optional("ios");
      if (ios_child)
      {
        state.add_child("io_service", *ios_child);
      }
      auto client_child= ctx->ptree.get_child_optional("client");
      if (client_child)
      {
        state.add_child("client", *client_child);
      }
    }
  }
  std::ostringstream os;
  craft::write_json(os, state, true);
  return os.str();
}

void update_var_log_level(MYSQL_THD, struct st_mysql_sys_var *,
                          void *, const void*)
{
  std::string str;
  switch (raft_log_level)
  {
  case RRP_LOG_ERROR:
    str= "error";
    break;
  case RRP_LOG_WARN:
    str= "warn";
    break;
  case RRP_LOG_INFO:
    str= "info";
    break;
  case RRP_LOG_DEBUG:
    str= "debug,";
    str+= raft_log_filter;
    break;
  }
  craft::Logger::config(str);
}

int raft_init(const char *node_address, rrp_handler_t *handlers)
try
{
  server_handlers= handlers;
  craft::Logger::logger_fn(logger_fn);
  update_var_log_level(nullptr, nullptr, nullptr, nullptr);
  raft::log_info() << "Initializing node '" << raft_node_id << "'";
  /* To get readable message histories in crash dumps. */
  mraft::init_capnp_field_handlers();
  if (!raft_node_id)
  {
    raft::log_error() << "raft-node-id is not defined.";
    return 1;
  }

  if (!node_address || node_address[0] == '\0') {
    raft::log_error() << "Node address not provided";
    return 1;
  }

  io_service_params.segment_id=
      Raft_replication_service::make_segment_id(raft_segment_id);
  /* Seed the outgoing source bind before construction (the ClusterIoService
     copies bind_address then). */
  io_service_params.bind_address= Raft_endpoints::source_bind(raft_bind_address);

  io_service= std::make_unique<craft::ClusterIoService>(
      get_raft_stream_factory(),
      rpc_reader,
      io_service_params,
      [](const craft::Address& address) {
        if (address.type() != craft::Address::Type::network)
        {
          return true;
        }
        const auto& addr_str= address.ip().to_string();
        rrp_const_buf_t addr_buf{addr_str.data(), addr_str.size()};
        const bool allow= server_handlers->allowlist_check(
                server_handlers->context, RRP_ALLOWLIST_IP, addr_buf);
        RAFT_LOG_DEBUG_F("replication_service") << "Allowlist check for '"
                << address << "' " << (allow ? "ALLOW": "REJECT");
        return allow;
      });
  /* Advertised endpoints (from node_address) and bind endpoints (from
     raft-bind-address) as separate concepts. */
  const Raft_endpoints endpoints= Raft_endpoints::from_config(
      *io_service, node_address, raft_bind_address,
      static_cast<unsigned short>(raft_server_listen_port),
      static_cast<unsigned short>(raft_sst_listen_port));
  raft::log_info() << "Server address advertised: "
                   << endpoints.advertised_server
                   << " bind: " << endpoints.bind_server;
  raft::log_info() << "SST address advertised: " << endpoints.advertised_sst
                   << " bind: " << endpoints.bind_sst;

  if (endpoints.advertised_server.empty())
  {
    raft::log_error() << "Node address is not defined.";
    return 1;
  }

  /* Advertise the node's SST address regardless of what the sockets bind to. */
  io_service->set_advertised_address(endpoints.advertised_sst);

  io_service->listen(endpoints.bind_sst);
  replication_service= std::make_unique<Raft_replication_service>(
      *io_service, raft_node_weight, endpoints, handlers);
  return 0;
}
catch (const std::exception &e)
{
  raft::log_error() << "Got exception during initialization: " << e.what();
  return 1;
}
catch (...)
{
  raft::log_error() << "Got unknown exception during initialization";
  return 1;
}

void raft_deinit()
{
  DBUG_ENTER("raft_deinit");
  if (io_service)
  {
    io_service->stop();
  }
  /* Wait until raft_run() has returned before deleting resources. */
  Raft_active_guard::wait_until_inactive();
  replication_service.reset();
  io_service.reset();
  DBUG_VOID_RETURN;
}

static boost::property_tree::ptree compose_error_ptree(const std::string& msg)
{
  boost::property_tree::ptree ret;
  std::istringstream is(msg);
  std::string line;
  while (std::getline(is, line))
  {
    boost::property_tree::ptree child;
    child.put("", line);
    ret.push_back(std::make_pair("", child));
  }
  return ret;
}

int raft_run()
{
  Raft_active_guard active_guard;
  DBUG_PRINT("raft", ("Running node %s", raft_node_id));
  int ret= 0;
  std::string error_msg;
  try
  {
    io_service->run();
  }
  catch (const craft::RuntimeError &e)
  {
    error_msg= e.what();
    raft::log_error() << "Caught exception: " << e.what();
    ret= 1;
  }
  catch (const craft::InvalidArgument &e)
  {
    error_msg= e.what();
    raft::log_error() << "Invalid argument: " << e.what();
    ret= 1;
  }
/* With debug builds we want to get the exact location of the
   error. */
#ifdef DBUG_OFF
  catch (const boost::exception& e)
  {
    raft::log_error() << "Got exception: " << boost::diagnostic_information(e);
    ret= 1;
  }
  catch (const kj::Exception& e)
  {
    error_msg= e.getDescription();
    raft::log_error() << "Serialization error: " << error_msg;
    ret= 1;
  }
  catch (const std::exception& e)
  {
    raft::log_error() << "Got exception: " << e.what();
    ret= 1;
  }
  catch (...)
  {
    error_msg= "Unknown exception";
    raft::log_error() << "Caught unknown exception";
    ret= 1;
  }
#endif /* DBUG_OFF */
  /* Stop IO service before dumping system state to avoid races
   * with background threads. */
  io_service->stop();
  if (ret)
  {
    std::string dump_file{std::string(raft_data_dir) + "/raft-crash.err"};
    raft::log_error() << "Exiting with error, writing crash dump to "
                     << dump_file;
    std::ofstream oss(dump_file);
    boost::property_tree::ptree state;
    state.add_child("raft_service", replication_service->as_ptree());
    state.add_child("error_msg", compose_error_ptree(error_msg));
    boost::property_tree::write_json(oss, state);
    replication_service->deliver_disconnected(0);
  }
  raft::log_info() << "IO service thread exiting";
  return ret;
}

static int raft_bootstrap(const rrp_connect_args_t *args)
try
{
  raft::log_info() << "Bootstrapping cluster " << args->cluster_name;
  std::string cluster_name_str{args->cluster_name};
  std::string node_name_str{args->node_name};
  std::string incoming_address_str{args->incoming_address};
  int64_t bootstrap_seqno= args->bootstrap_seqno;
  return !io_service->post([cluster_name= cluster_name_str,
                            node_name= node_name_str,
                            incoming_address= incoming_address_str,
                            cluster_config= args->cluster_config,
                            provider_position= args->start_position,
                            bootstrap_seqno](auto) {
    replication_service->bootstrap(cluster_name, node_name, incoming_address,
                                   cluster_config, provider_position,
                                   bootstrap_seqno);
  });
}
catch (const craft::RuntimeError &e)
{
  raft::log_error() << "Failed to bootstrap cluster: " << e.what();
  return 1;
}
catch (const craft::BasicException &e)
{
  raft::log_error() << "Failed to bootstrap cluster: " << e.what();
  return 1;
}

static int raft_connect_run(const rrp_connect_args_t *args)
try
{
  raft::log_info() << "Connecting to the cluster " << args->cluster_name
                  << " with address " << args->cluster_address
                  << " start position: " << args->start_position;
  std::string cluster_name_str{args->cluster_name};
  std::string node_name_str{args->node_name};
  auto cluster_addresses= make_cluster_address_list(args->cluster_address);
  if (cluster_addresses.empty())
  {
    raft::log_error()
        << "Failed to connect to cluster, invalid cluster address: "
        << args->cluster_address;
    return 1;
  }
  std::string incoming_address_str{args->incoming_address};
  return !io_service->post(
      [cluster_name= std::move(cluster_name_str),
       node_name= std::move(node_name_str),
       cluster_addresses= std::move(cluster_addresses),
       incoming_address= std::move(incoming_address_str),
       start_position= args->start_position](auto) {
        replication_service->connect(cluster_name, node_name,
                                     cluster_addresses, incoming_address,
                                     start_position);
      });
}
catch (const craft::RuntimeError &e)
{
  raft::log_error() << "Failed to connect to cluster: " << e.what();
  return 1;
}
catch (const craft::BasicException &e)
{
  raft::log_error() << "Failed to connect to cluster: " << e.what();
  return 1;
}
catch (const craft::InvalidArgument &e)
{
  raft::log_error() << "Failed to connect to cluster: " << e.what();
  return 1;
}

int raft_connect(const rrp_connect_args_t *args)
{
  if (args->bootstrap)
  {
    return raft_bootstrap(args);
  }

  return raft_connect_run(args);
}

int raft_disconnect()
{
  struct notify_context
  {
    std::mutex mutex{};
    std::condition_variable cond{};
    bool disconnected{false};
  };
  auto ctx= std::make_shared<notify_context>();
  /* Release the waiting thread below. Must run on every path out of the
     posted operation -- if a synchronous failure skips it, the caller blocks
     on ctx->cond forever. */
  auto notify_disconnected= [ctx]() {
    std::lock_guard<std::mutex> lock{ctx->mutex};
    ctx->disconnected= true;
    ctx->cond.notify_one();
  };
  if (io_service->post([notify_disconnected](auto ec) {
        if (ec)
        {
          /* The IO service was stopped and all operations
           were canceled. */
          notify_disconnected();
          return;
        }
        try
        {
          replication_service->disconnect(notify_disconnected);
        }
        catch (const std::exception &e)
        {
          /* disconnect() threw synchronously. Signal the waiter so it does
             not block forever waiting for a completion that will never be
             delivered. */
          raft::log_error() << "Failed to disconnect: " << e.what();
          notify_disconnected();
        }
        catch (...)
        {
          /* Same reasoning for a non-std::exception throw: the contract of
             this handler is that the waiter is always released. */
          raft::log_error() << "Failed to disconnect: unknown exception";
          notify_disconnected();
        }
      }))
  {
    std::unique_lock<std::mutex> lock{ctx->mutex};
    while (!ctx->disconnected)
    {
      ctx->cond.wait(lock);
    }
  }
  return 0;
}

int raft_sync_wait(rrp_command_handler_t handler)
{
  return !io_service->post([handler](const auto &ec) {
    if (ec)
    {
      handler.handle(handler.ctx, 1, nullptr);
      return;
    }
    replication_service->sync_wait(handler);
  });
}

int raft_error_on_apply(rrp_apply_error_t *ae)
{
  auto ret= io_service->post(
    [ae](const craft::error_code &ec)
    {
      if (ec)
      {
        return;
      }
      replication_service->submit_apply_error_vote_with_lock(ae);
    }
  );
  return !ret;
}

int raft_certify(rrp_write_set_t *write_set,
                 bool (*is_bf_aborted_fn)(void *), void *ctx)
{
  return !io_service->post([write_set, is_bf_aborted_fn, ctx](const auto &ec) {
    if (ec)
    {
      replication_service->cancel_certify(write_set);
      return;
    }

    replication_service->certify(write_set, is_bf_aborted_fn, ctx);
  });
}

void raft_release_committed(int64_t position)
{
  io_service->post([position](const auto &ec) {
    if (ec)
    {
      return;
    }
    replication_service->release_committed(position);
  });
}

int raft_desync(rrp_command_handler_t handler)
{
  return !io_service->post([handler](const auto& ec) {
    if (ec) {
      handler.handle(handler.ctx, ECANCELED, nullptr);
      return;
    }
    replication_service->desync(handler);
  });
}

int raft_resync(rrp_command_handler_t handler)
{
  return !io_service->post([handler](const auto& ec) {
    if (ec) {
      handler.handle(handler.ctx, ECANCELED, nullptr);
      return;
    }
    replication_service->resync(handler);
  });
}

int raft_pause(rrp_command_handler_t handler)
{
  return !io_service->post([handler](const auto &ec) {
    if (ec)
    {
      handler.handle(handler.ctx, 1, nullptr);
      return;
    }
    replication_service->pause(handler);
  });
}

int raft_resume(rrp_command_handler_t handler)
{
  return !io_service->post([handler](const auto &ec) {
    if (ec)
    {
      handler.handle(handler.ctx, 1, nullptr);
      return;
    }
    replication_service->resume(handler);
  });
}

int raft_sst_sent(rrp_seqno_t seqno, int err)
{
  return !io_service->post([seqno, err](const auto &ec) {
    if (ec)
    {
      return;
    }
    replication_service->sst_sent(seqno, err);
  });
}

int raft_set_node_isolation(rrp_node_isolation_t rrp_isolation)
{
  raft::log_info() << "Setting isolation to " << rrp_isolation;
  craft::ClusterIoService::NodeIsolation isolation=
      craft::ClusterIoService::NodeIsolation::none;
  switch (rrp_isolation)
  {
  case RRP_NODE_ISOLATION_NONE:
    isolation= craft::ClusterIoService::NodeIsolation::none;
    break;
  case RRP_NODE_ISOLATION_CONNECTIVITY:
    isolation= craft::ClusterIoService::NodeIsolation::connectivity;
    break;
  case RRP_NODE_ISOLATION_DISCONNECTED:
    // Handle disconnected case - this will be processed in the lambda
    break;
  }

  Raft_replication_server_manager::set_node_isolation(isolation);
  return !io_service->post([isolation, rrp_isolation](const auto &ec) {
    if (ec)
    {
      return;
    }
    if (rrp_isolation == RRP_NODE_ISOLATION_DISCONNECTED)
    {
      throw craft::RuntimeError("Isolation/disconnect");
    }
    io_service->set_node_isolation(isolation);
  });
}

void raft_cert_failures_for_each(
    const std::function<bool(const Raft_cert_failure &)> &fn)
{
  std::lock_guard<std::mutex> lock(cert_failures_mutex);
  for (const auto &i : cert_failures)
  {
    if (!fn(i))
      break;
  }
}

void raft_cluster_connections_for_each(
    const std::function<bool(const Raft_cluster_connection &)> &fn)
{
  std::lock_guard<std::mutex> lock(io_service_observer_mutex);
  for (const auto &i : cluster_connections)
  {
    if (!fn(i.second))
      break;
  }
}

void raft_timers_for_each(const std::function<bool(const Raft_timer&)> &fn)
{
  std::lock_guard<std::mutex> lock{io_service_observer_mutex};
  for (const auto &i : timers)
  {
    if (!fn(i.second))
      break;
  }
}

void raft_rpc_msg_sent_for_each(const std::function<bool(const Raft_rpc_msg&)> &fn)
{
  std::lock_guard<std::mutex> lock{io_service_observer_mutex};
  for (const auto &i : rpc_sent)
  {
    if (!fn(i.second))
      break;
  }
}

PSI_socket_key get_raft_socket_key()
{
  if (server_handlers)
    return server_handlers->get_psi_socket_key();
  return 0;
}
