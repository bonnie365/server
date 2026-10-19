/* Copyright 2022,2026 Codership Oy <http://www.codership.com>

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

#ifndef RAFT_SERVICE_H
#define RAFT_SERVICE_H

#include <mysql/plugin_raft_replication.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>

/* Plugin interface */
void update_var_log_level(MYSQL_THD, struct st_mysql_sys_var *, void *,
                          const void *);
int raft_init(const char *, rrp_handler_t *);
void raft_deinit();
int raft_run();
int raft_connect(const rrp_connect_args_t *);
int raft_disconnect();
int raft_sync_wait(rrp_command_handler_t);
int raft_error_on_apply(rrp_apply_error_t*);
int raft_certify(rrp_write_set_t*, bool (*is_bf_aborted_fn)(void*), void *ctx);
void raft_release_committed(int64_t);
int raft_desync(rrp_command_handler_t);
int raft_resync(rrp_command_handler_t);
int raft_pause(rrp_command_handler_t);
int raft_resume(rrp_command_handler_t);
int raft_sst_sent(rrp_seqno_t, int);
int raft_set_node_isolation(rrp_node_isolation_t);
/* Global variables. These are defined in raft.cc */
extern char *raft_node_id;
extern uint raft_node_weight;
extern char *raft_bind_address;
extern unsigned int raft_sst_listen_port;
extern unsigned int raft_server_listen_port;
extern char *raft_data_dir;
extern char* raft_log_filter;
extern unsigned long int raft_log_level;
extern uint raft_flow_control_drift_limit;
extern uint raft_flow_control_max_throttle_rate;
extern unsigned long long raft_event_store_file_size;
extern unsigned long long raft_event_store_max_memory;
extern unsigned long long raft_event_store_max_size;
extern unsigned long long raft_applied_event_memory_limit;
extern uint raft_heartbeat_timeout;
extern uint raft_follower_timeout;
extern uint raft_candidate_timeout;
extern uint raft_max_candidate_timeout;
extern uint raft_eviction_timeout;
extern uint raft_liveness_timeout;
extern uint raft_max_reconnect_attempts;
extern int raft_leadership_priority;
/* TLS/SSL configuration, defined in raft_tls_stream.cc */
extern unsigned long int raft_tls_mode;
extern char *raft_ssl_key;
extern char *raft_ssl_cert;
extern char *raft_ssl_client_key;
extern char *raft_ssl_client_cert;
extern char *raft_ssl_ca;
extern char *raft_ssl_capath;
extern char *raft_ssl_cipher;
extern char *raft_ssl_crl;
extern char *raft_ssl_crlpath;
extern unsigned long long raft_tls_version;
extern char *raft_ssl_ciphersuites;
extern unsigned int raft_ssl_verify_depth;
extern unsigned int raft_ssl_verbose;
extern ulong raft_log_durability;
extern const char* raft_log_durability_names[];
extern char *raft_segment_id;

/** Status variables. */
struct Raft_status
{
  /** Index of the last log event which was processed. */
  long long current_log_index{};
  long long flow_control_queue_length{};
  long long flow_control_last_committed_drift{};
  long long flow_control_requested{};
  my_bool flow_control_active{};
};

/** Applied event memory accounting, see
 * Raft_replication_service::charge_applied_event().
 *
 * Written from the IO thread only, read from client threads serving
 * SHOW STATUS, hence the atomics. */
struct Raft_applied_event_memory_status
{
  /** Payload bytes of remote write sets handed to the server which have
   * not been reported committed yet. */
  std::atomic<unsigned long long> bytes{0};
  /** High water mark of bytes since server start. */
  std::atomic<unsigned long long> bytes_max{0};
  /** Number of write sets accounted in bytes. */
  std::atomic<unsigned long long> events{0};
  /** Non-zero while event delivery is paused because bytes exceeded
   * raft_applied_event_memory_limit. */
  std::atomic<unsigned long long> paused{0};
  /** Number of times event delivery has been paused on the limit. */
  std::atomic<unsigned long long> pauses{0};
};

extern Raft_applied_event_memory_status raft_applied_event_memory_status;

/** Read current leader node ID into buf which has
 * maximum size of len.
 */
void raft_get_current_leader_node_id(char *buf, size_t len);
/** Read current leader term.
 */
long long raft_get_current_leader_term();
/** Read current node ID into buf which has
 * maximum size of len.
 */
void raft_get_node_id(char *buf, size_t len);

/** Read current segment ID into buf which has
 * maximum size of len.
 */
void raft_get_segment_id(char *buf, size_t len);

/** Read the version last reported by the local mariadb-raft-server
 * process into buf which has maximum size of len. "unknown" until the
 * process has printed its startup banner, or after it stops.
 */
void raft_get_server_version(char *buf, size_t len);

/** Read the build/source revision last reported by the local
 * mariadb-raft-server process into buf which has maximum size of len.
 * "unknown" until the process has printed its startup banner, or
 * after it stops.
 */
void raft_get_server_revision(char *buf, size_t len);

/** Record the version and build/source revision last reported by the
 * local mariadb-raft-server process, parsed from its startup banner
 * line. Both fields are set together under one lock. Pass "unknown"
 * for both to reset, e.g. when the process stops.
 */
void raft_set_server_version_revision(const std::string &version,
                                       const std::string &revision);

/** Return the plugin internal status as a JSON string. */
std::string raft_get_plugin_status_json();


extern Raft_status raft_status;

struct Raft_flow_control_status
{
  long long queue_length{};
  long long last_committed_drift{};
  long long num_requested{};
  bool active{};
};

struct Raft_event_store_status
{
  unsigned long long disk_total_bytes{};
  unsigned long long disk_bytes_read{};
  unsigned long long disk_bytes_written{};
  unsigned long long memory_bytes{};
  long long first_index{};
  long long last_index{};
};

extern Raft_event_store_status raft_event_store_status;
extern Raft_flow_control_status raft_flow_control_status;

/** Raft server latency statistics in microseconds.
 * Parsed from raft-server JSON status. */
struct Raft_server_latency_status
{
  unsigned long long certification_p50_us{};
  unsigned long long certification_p99_us{};
  unsigned long long certification_p999_us{};
  unsigned long long certification_max_us{};
  unsigned long long log_write_p50_us{};
  unsigned long long log_write_p99_us{};
  unsigned long long log_write_p999_us{};
  unsigned long long log_write_max_us{};
  unsigned long long log_flush_p50_us{};
  unsigned long long log_flush_p99_us{};
  unsigned long long log_flush_p999_us{};
  unsigned long long log_flush_max_us{};
  unsigned long long log_sync_p50_us{};
  unsigned long long log_sync_p99_us{};
  unsigned long long log_sync_p999_us{};
  unsigned long long log_sync_max_us{};
  unsigned long long flow_control_wait_p50_us{};
  unsigned long long flow_control_wait_p99_us{};
  unsigned long long flow_control_wait_p999_us{};
  unsigned long long flow_control_wait_max_us{};
  unsigned long long server_task_p50_us{};
  unsigned long long server_task_p99_us{};
  unsigned long long server_task_p999_us{};
  unsigned long long server_task_max_us{};
};

extern Raft_server_latency_status raft_server_latency_status_data;

/** Raft event batch statistics from raft-server status. */
struct Raft_event_batch_status
{
  double event_batch_mean{};
  long long event_batch_max{};
};

extern Raft_event_batch_status raft_event_batch_status_data;

/** Raft server instance information from raft-server status. */
struct Raft_server_instance
{
  std::string id;
  long long next_index{};
  long long match_index{};
  long long min_log_index{};
  std::string address;
  long long leadership_priority{};
  unsigned long long response_latency_count{};
  unsigned long long response_latency_p50_us{};
  unsigned long long response_latency_p99_us{};
  unsigned long long response_latency_p999_us{};
  unsigned long long response_latency_max_us{};
};

/** Write set replication latency statistics in microseconds.
 * Percentiles are computed over a 60-second rolling window. */
struct Raft_local_write_set_latency_status
{
  unsigned long long p50_us{};
  unsigned long long p99_us{};
  unsigned long long p999_us{};
  unsigned long long max_us{};
};

Raft_local_write_set_latency_status raft_get_local_write_set_latency_status();

/** Write set apply latency statistics in microseconds.
 * Measures time from handle_write_set() to release_committed().
 * Percentiles are computed over a 60-second rolling window. */
struct Raft_apply_latency_status
{
  unsigned long long p50_us{};
  unsigned long long p99_us{};
  unsigned long long p999_us{};
  unsigned long long max_us{};
};

Raft_apply_latency_status raft_get_apply_latency_status();

/* Certification conflicts. */
struct Raft_cert_failure
{
  std::string victim_node_id{};
  long long victim_log_index{};
  std::string granted_node_id{};
  long long granted_log_index{};
  std::string annot{};
  std::string victim_key_path{};
  std::string granted_key_path{};
};

/* Iterate over certification failures collection until fn returns false. */
void raft_cert_failures_for_each(
    const std::function<bool(const Raft_cert_failure &)> &fn);

/* Cluster connections */
struct Raft_cluster_connection
{
  intptr_t id;
  std::string local_endpoint;
  std::string remote_endpoint;
  long send_buffer_size;
};
void raft_cluster_connections_for_each(
    const std::function<bool(const Raft_cluster_connection &)> &fn);

/* Timers */
struct Raft_timer
{
  std::string name;
  std::chrono::steady_clock::time_point expires_at;
};
void raft_timers_for_each(const std::function<bool(const Raft_timer &)> &fn);

/* RPC messages */
struct Raft_rpc_msg
{
  std::string type;
  size_t count;
  size_t bytes_transferred;
};
void raft_rpc_msg_sent_for_each(
    const std::function<bool(const Raft_rpc_msg &)> &fn);

#endif /* RAFT_SERVICE_H */
