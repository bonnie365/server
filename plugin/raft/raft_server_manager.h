//
// Copyright (C) 2025,2026 MariaDB plc
//

#ifndef RAFT_SERVER_MANAGER_H
#define RAFT_SERVER_MANAGER_H

#include <unistd.h>
#include <functional>
#include "raft_service.h"

// Standalone process management functions
// These are always available regardless of compilation context
bool raft_server_start_process(const char *data_dir);
void raft_server_stop_process();
bool raft_server_is_process_running();
void raft_server_get_status();
void raft_server_cluster_connections_for_each(
    const std::function<bool(const Raft_cluster_connection &)> &fn);
void raft_server_timers_for_each(
    const std::function<bool(const Raft_timer &)> &fn);
void raft_server_rpc_msg_sent_for_each(
    const std::function<bool(const Raft_rpc_msg &)> &fn);
bool raft_server_event_store_status(Raft_event_store_status *status);
bool raft_server_flow_control_status(Raft_flow_control_status *status);
bool raft_server_latency_status(Raft_server_latency_status *status);
bool raft_server_event_batch_status(Raft_event_batch_status *status);
void raft_server_instances_for_each(
    const std::function<bool(const Raft_server_instance &)> &fn);
int raft_server_set_variable(const std::string &variable_name,
                       const std::string &value);
int raft_server_reload_ssl();
std::string raft_server_get_status_json();
#ifndef RAFT_SERVER_MANAGER_MINIMAL

#include <memory>
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <utility>
#include <vector>

#include "craft/error_code.hpp"
#include "craft/types.hpp"
#include "craft/id.hpp"
#include "craft/segment_id.hpp"
#include "craft/address.hpp"
#include "craft/cluster_io_service.hpp"
#include "craft/ptree.hpp"

/**
 * Cluster metadata parameters for bootstrap
 * Based on ClusterMeta from raft_app_meta.capnp
 */
struct ClusterMeta
{
  craft::Id cluster_id;          // Unique cluster ID
  uint32_t wsrep_gtid_domain_id; // Wsrep GTID domain ID
};

/**
 * Start parameters for server manager initialization
 */
struct ServerManagerStartParams
{
  craft::Id cluster_id;
  std::vector<craft::Address> cluster_addresses;
  craft::Id own_id;
  int weight;
  craft::Address server_listen_address;
  craft::Address advertised_address;
  craft::Address local_address;
  std::string cluster_name;
  unsigned long int log_level;
  std::string log_filter;
  unsigned int flow_control_drift_limit;
  unsigned int flow_control_max_throttle_rate;
  unsigned long long event_store_file_size;
  unsigned long long event_store_max_memory;
  unsigned long long event_store_max_size;
  unsigned int heartbeat_timeout;
  unsigned int follower_timeout;
  unsigned int candidate_timeout;
  unsigned int max_candidate_timeout;
  int leadership_priority;

  // Bootstrap seqno from wsrep GTID binlog state
  int64_t bootstrap_seqno{0};

  // SSL/TLS parameters
  std::string tls_mode;
  std::string ssl_key;
  std::string ssl_cert;
  std::string ssl_client_key;
  std::string ssl_client_cert;
  std::string ssl_ca;
  std::string ssl_ca_path;
  std::string ssl_crl;
  std::string ssl_crl_path;
  std::string tls_version;
  std::string ssl_cipher;
  std::string ssl_ciphersuites;
  unsigned int ssl_verify_depth;
  unsigned int ssl_verbose;
  std::string log_durability;
  craft::SegmentId segment_id;
};

/**
 * Manager class for MariaDB Raft server
 */
class Raft_replication_server_manager
{
public:
  using BootstrapCallback=
      std::function<void(craft::ErrorCode, const std::string &, craft::Index)>;
  using CompleteCallback=
      std::function<void(craft::ErrorCode, const std::string &)>;

  Raft_replication_server_manager() = default;
  ~Raft_replication_server_manager() = default;
  // Non-copyable
  Raft_replication_server_manager(const Raft_replication_server_manager &)=
      delete;
  Raft_replication_server_manager &
  operator=(const Raft_replication_server_manager &)= delete;

  /**
   * Bootstrap the cluster
   */
  void bootstrap(const ServerManagerStartParams &start_params,
                 craft::Index start_position, const ClusterMeta &cluster_meta,
                 BootstrapCallback cb);

  /**
   * Start the server and join existing cluster
   */
  void start(const ServerManagerStartParams &start_params,
             craft::Index start_position, CompleteCallback cb);

  /**
   * Stop the server
   */
  void stop(CompleteCallback cb);

  /**
   * Remove from cluster
   */
  void remove_from_cluster(CompleteCallback cb);

  /**
   * Static methods for process management
   */
  static bool start_process(const std::string &data_dir);
  static void stop_process();
  static bool is_process_running();
  static void
  set_node_isolation(craft::ClusterIoService::NodeIsolation isolation);
  /*
   * Static methods for status
   */
  static void get_status();
  static void cluster_connections_for_each(
      const std::function<bool(const Raft_cluster_connection &)> &fn);
  static void timers_for_each(
      const std::function<bool(const Raft_timer &)> &fn);
  static void rpc_msg_sent_for_each(
      const std::function<bool(const Raft_rpc_msg &)> &fn);
  static bool event_store_status(Raft_event_store_status &status);
  static bool flow_control_status(Raft_flow_control_status &status);
  static bool latency_status(Raft_server_latency_status &status);
  static bool event_batch_status(Raft_event_batch_status &status);
  static void server_instances_for_each(
      const std::function<bool(const Raft_server_instance &)> &fn);

  /**
   * Set a variable dynamically
   * @param variable_name Name of the variable to set
   * @param value New value for the variable
   * @return 0 on success, error code on failure
   */
  static int set_variable(const std::string &variable_name,
                         const std::string &value);

  /**
   * Make the raft server process re-read its TLS material. Its
   * established connections keep the material they were built with.
   * @return 0 on success, error code on failure
   */
  static int reload_ssl();

  /**
   * Query the master keys referenced by logfiles currently on disk.
   * Sends GET_ENCRYPTION_KEYS and parses the JSON response (Section 4.3 of
   * DATA-AT-REST_ENCRYPTION.md). The output vector may be empty if no
   * encrypted logfiles exist.
   * @return 0 on success, error code on failure.
   */
  static int get_used_encryption_keys(
      std::vector<std::pair<long long, long long>> &out);

  /**
   * Push a master encryption key into the Raft server's key registry.
   * Sends SET_ENCRYPTION_KEY (Section 4.2). The key bytes must be hex-encoded;
   * caller is responsible for wiping the buffer afterwards.
   * @return 0 on success, error code on failure.
   */
  static int set_encryption_key_command(long long key_id, long long key_version,
                                        const std::string &hex_key);

  /**
   * Turn encryption of newly created Raft logfiles on or off at runtime.
   * Sends SET_ENCRYPTION_ENABLE. Independent of key material: enabling
   * requires a master key to already have been pushed via
   * SET_ENCRYPTION_KEY (the server rejects it otherwise), while disabling is
   * always accepted. Already-encrypted files and pushed keys are unaffected
   * either way -- this only changes the policy for files created from now on.
   * @return 0 on success, error code on failure.
   */
  static int set_encryption_enable_command(bool enable);

  /**
   * Get the server status as JSON string
   * @return JSON string representation of the server status
   */
  static std::string get_status_json();

  struct OperationLock
  {
    OperationLock()
    {
      Raft_replication_server_manager::operation_monitor.enter();
    }
    ~OperationLock()
    {
      Raft_replication_server_manager::operation_monitor.leave();
    }
    OperationLock(const OperationLock &)= delete;
    OperationLock &operator=(const OperationLock &)= delete;
  };
  static OperationLock get_operation_lock()
  {
    return OperationLock();
  }
private:
  // Forward declaration for PIMPL pattern
  struct ProcessInfo;

  /**
   * Monitor for operation execution.
   */
  struct OperationMonitor
  {
    std::condition_variable cv{};
    std::mutex mutex{};
    bool operation_in_progress{false};

    /** Acquire the critical section. Blocks until the critical section is
     * available. */
    void enter()
    {
      std::unique_lock<std::mutex> lock(mutex);
      while (operation_in_progress)
      {
        cv.wait(lock);
      }
      operation_in_progress= true;
    }

    /** Release the critical section. */
    void leave()
    {
      std::unique_lock<std::mutex> lock(mutex);
      operation_in_progress= false;
      cv.notify_all();
    }
  };

  /*
   * Locking protocol for operation execution:
   * - Use enter() to block until the critical section is available
   * - Use leave() to release the critical section
   * The operation monitor must be held for the entire duration of the operation
   * execution.
   */
  static OperationMonitor operation_monitor;

  // Process state
  static std::unique_ptr<ProcessInfo> process_info_;

  // Latest fetched status
  static std::mutex status_mutex;
  static craft::Ptree status;
  static Raft_event_store_status event_store_status_;
  static bool event_store_status_valid_;
  static Raft_flow_control_status flow_control_status_;
  static bool flow_control_status_valid_;
  static Raft_server_latency_status latency_status_;
  static bool latency_status_valid_;
  static std::chrono::steady_clock::time_point last_status_fetch_time_;

  // Command execution
  static void send_command(const std::string &command, CompleteCallback cb);
  void send_bootstrap_command(const ServerManagerStartParams &start_params,
                              craft::Index start_position,
                              const ClusterMeta &cluster_meta,
                              BootstrapCallback cb);

  // Response parsing
  static void parse_response(const std::string &response, CompleteCallback cb);
  void parse_bootstrap_response(const std::string &response,
                                BootstrapCallback cb);

  // Helper methods
  static std::string
  serialize_start_params(const ServerManagerStartParams &params);
  static std::string serialize_cluster_meta(const ClusterMeta &meta);
  static std::string log_level_to_string(unsigned long int log_level);
  static void log_raft_server_line(const std::string &line);
  static void stderr_reader_thread();
  static bool write_to_process(const std::string &data);
  /* Like write_to_process(), but writes straight to the child's stdin pipe fd,
     bypassing the opstream's internal streambuf. That streambuf keeps an
     un-wipeable heap copy of whatever passes through it, so it must not be used
     for key material. Use only for sensitive payloads. */
  static bool write_to_process_secure(const std::string &data);
  static std::string read_from_process();
};


#endif // RAFT_SERVER_MANAGER_MINIMAL

#endif // RAFT_SERVER_MANAGER_H
