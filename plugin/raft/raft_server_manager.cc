//
// Copyright (C) 2025 MariaDB plc
//

#include "raft_server_manager.h"
#include "raft_logger.h"
#include "raft_helpers.h"
#include "raft_tls_stream.h"
/* my_global.h included in raft_tls_stream.h might undef this */
#ifndef STDERR_FILENO
#define STDERR_FILENO 2
#endif

#include "mysql/plugin_raft_replication.h" // RRP_LOG_*

#define BOOST_PROCESS_VERSION 1
#include <boost/version.hpp>
#if BOOST_VERSION >= 108600
#include <boost/process/v1.hpp>
#else
#include <boost/process.hpp>
#endif
#include <boost/asio.hpp>
#include <sstream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <signal.h>
#include <sys/types.h>
#include <cctype>
#include <cstring>
#include <openssl/crypto.h> // OPENSSL_cleanse

#include "mariadb.h"
#include "my_dbug.h"
#include "scope.h"
#ifndef DBUG_OFF
#define RAFT_SERVER_MANAGER_DEBUG 1
#endif /* DBUG_OFF */
#ifdef RAFT_SERVER_MANAGER_DEBUG
#include <cstdio>
#include <iostream>

static void print_gdb_backtrace(pid_t pid) {
    std::cerr << "=== GDB backtrace of mariadb-raft-server (pid " << pid << ") ===\n";
    std::string cmd = "gdb -batch -ex \"thread apply all bt\" -p " + std::to_string(pid) + " 2>&1";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        std::cerr << "Failed to execute gdb\n";
        return;
    }
    char buffer[256];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        std::cerr << buffer;
    }
    int rc = pclose(pipe);
    if (rc != 0) {
        std::cerr << "gdb exited with code " << rc << "\n";
    }
    std::cerr << "=== End of backtrace ===\n";
}
#endif // RAFT_SERVER_MANAGER_DEBUG

namespace
{

// Close a child stdout/stderr (read) stream.
inline void raft_close_read_stream(boost::process::ipstream &stream)
{
  if (stream.pipe().is_open())
    stream.pipe().close();
}

// Flush and close a child stdin (write) stream, signalling EOF to the child.
inline void raft_close_write_stream(boost::process::opstream &stream)
{
  stream.flush(); // push buffered bytes (basic_pipebuf::sync) before closing
  if (stream.pipe().is_open())
    stream.pipe().close();
}

} // anonymous namespace

struct Raft_replication_server_manager::ProcessInfo
{
  std::unique_ptr<boost::process::child> child;
  std::unique_ptr<boost::process::opstream> stdin_stream;
  std::unique_ptr<boost::process::ipstream> stdout_stream;
  std::unique_ptr<boost::process::ipstream> stderr_stream;
  std::thread stderr_thread;
  std::atomic<bool> running{false};
  boost::asio::io_context io_context;
  /** Safely free resources before destruction. */
  void reset() noexcept
  {
    if (stdout_stream)
    {
      raft_close_read_stream(*stdout_stream);
      stdout_stream.reset();
    }
    if (stderr_stream)
    {
      raft_close_read_stream(*stderr_stream);
      stderr_stream.reset();
    }
    if (stdin_stream)
    {
      bool error= false;
      try
      {
        raft_close_write_stream(*stdin_stream);
      }
      catch (const std::exception &e)
      {
        error= true;
        /* stdin_stream.reset() will throw uncatchable exception resuting in
         * terminate. Fall back to closing the underlying pipe directly: it
         * never flushes, so it cannot fail on a broken pipe. */
        craft::log_warn() << "Caught exception closing stdin_stream: "
                          << e.what();
        try
        {
          if (stdin_stream->pipe().is_open())
            stdin_stream->pipe().close();
          DBUG_ASSERT(!stdin_stream->pipe().is_open());
        }
        catch (const std::exception &e)
        {
          craft::log_warn() << "Swallowed exception closing stdin_stream pipe: "
                            << e.what();
        }
      }
      try
      {
        stdin_stream.reset();
        if (error)
          craft::log_info() << "Succesfully closed and reset stdin_stream";
      }
      catch (const std::exception &e)
      {
        craft::log_warn() << "Swallowed exception in stdin_stream.reset(): "
                          << e.what();
      };
    }
  }

  ~ProcessInfo() { reset(); /* in case it wasn't called before */ }
};

// Static members
Raft_replication_server_manager::OperationMonitor
    Raft_replication_server_manager::operation_monitor;
std::unique_ptr<Raft_replication_server_manager::ProcessInfo>
    Raft_replication_server_manager::process_info_;
std::mutex Raft_replication_server_manager::status_mutex;
craft::Ptree Raft_replication_server_manager::status;
Raft_event_store_status Raft_replication_server_manager::event_store_status_;
bool Raft_replication_server_manager::event_store_status_valid_{false};
Raft_flow_control_status Raft_replication_server_manager::flow_control_status_;
bool Raft_replication_server_manager::flow_control_status_valid_{false};
Raft_server_latency_status Raft_replication_server_manager::latency_status_;
bool Raft_replication_server_manager::latency_status_valid_{false};
std::chrono::steady_clock::time_point
    Raft_replication_server_manager::last_status_fetch_time_{};

namespace
{
bool parse_connection_node(const craft::Ptree &node,
                           Raft_cluster_connection &connection)
{
  auto id_str= node.get<std::string>("id", "");
  if (id_str.empty())
  {
    return false;
  }

  try
  {
    auto id_value= std::stoull(id_str, nullptr, 0);
    connection.id= static_cast<intptr_t>(id_value);
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft connection id '" << id_str
                    << "': " << e.what();
    return false;
  }

  connection.local_endpoint= node.get<std::string>("local_endpoint", "");
  connection.remote_endpoint= node.get<std::string>("remote_endpoint", "");
  connection.send_buffer_size= node.get<long>("send_buffer_size", 0);

  return true;
}

bool parse_timer_node(const std::string &name, const craft::Ptree &node,
                      Raft_timer &timer)
{
  timer.name= name;
  const auto &value= node.data();
  if (value.empty())
  {
    raft::log_warn() << "Timer '" << name << "' missing value";
    return false;
  }

  long long expires_from_now= 0;
  try
  {
    expires_from_now= std::stoll(value);
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft timer '" << name
                    << "' value '" << value << "': " << e.what();
    return false;
  }

  timer.expires_at= craft::ClockSource::now() +
                    std::chrono::microseconds(expires_from_now);

  return true;
}

bool parse_event_store_node(const craft::Ptree &node,
                            Raft_event_store_status &status)
{
  try
  {
    status.disk_total_bytes= node.get<unsigned long long>("disk_total_bytes", 0);
    status.disk_bytes_read= node.get<unsigned long long>("disk_bytes_read", 0);
    status.disk_bytes_written=
        node.get<unsigned long long>("disk_bytes_written", 0);
    status.memory_bytes= node.get<unsigned long long>("memory_bytes", 0);
    status.first_index= node.get<long long>("first_index", 0);
    status.last_index= node.get<long long>("last_index", 0);
    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft event store status: " << e.what();
  }
  return false;
}

bool parse_rpc_msg_node(const std::string &name, const craft::Ptree &node,
                        Raft_rpc_msg &rpc_msg)
{
  try
  {
    rpc_msg.type= name;
    rpc_msg.count= node.get<size_t>("count", 0);
    rpc_msg.bytes_transferred= node.get<size_t>("bytes", 0);
    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft RPC msg status: " << e.what();
  }
  return false;
}

bool parse_flow_control_node(const craft::Ptree &node,
                             Raft_flow_control_status &status)
{
  try
  {
    auto queue_length_str= node.get<std::string>("queue_length", "0");
    auto drift_str= node.get<std::string>("last_committed_drift", "0");
    auto num_requested_str= node.get<std::string>("num_requested", "0");
    auto active_str= node.get<std::string>("active", "false");

    status.queue_length= std::stoll(queue_length_str);
    status.last_committed_drift= std::stoll(drift_str);
    status.num_requested= std::stoll(num_requested_str);

    if (active_str == "1" || active_str == "true" || active_str == "TRUE" ||
        active_str == "True")
    {
      status.active= true;
    }
    else if (active_str == "0" || active_str == "false" ||
             active_str == "FALSE" || active_str == "False")
    {
      status.active= false;
    }
    else
    {
      raft::log_warn() << "Unexpected value for Raft flow control 'active': '"
                      << active_str << "'";
      status.active= false;
    }

    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft flow control status: "
                    << e.what();
  }
  return false;
}

bool parse_latency_status(const craft::Ptree &root,
                          Raft_server_latency_status &status)
{
  try
  {
    /* Parse craft_server.statistics.certification_latency etc */
    auto craft_server= root.get_child_optional("craft_server");
    if (craft_server)
    {
      auto statistics= craft_server->get_child_optional("statistics");
      if (statistics)
      {
        auto cert_lat= statistics->get_child_optional("certification_latency");
        if (cert_lat)
        {
          status.certification_p50_us=
              cert_lat->get<unsigned long long>("p50_us", 0);
          status.certification_p99_us=
              cert_lat->get<unsigned long long>("p99_us", 0);
          status.certification_p999_us=
              cert_lat->get<unsigned long long>("p999_us", 0);
          status.certification_max_us=
              cert_lat->get<unsigned long long>("max_us", 0);
        }

        auto write_lat= statistics->get_child_optional("log_write_latency");
        if (write_lat)
        {
          status.log_write_p50_us=
              write_lat->get<unsigned long long>("p50_us", 0);
          status.log_write_p99_us=
              write_lat->get<unsigned long long>("p99_us", 0);
          status.log_write_p999_us=
              write_lat->get<unsigned long long>("p999_us", 0);
          status.log_write_max_us=
              write_lat->get<unsigned long long>("max_us", 0);
        }

        auto flush_lat= statistics->get_child_optional("log_flush_latency");
        if (flush_lat)
        {
          status.log_flush_p50_us=
              flush_lat->get<unsigned long long>("p50_us", 0);
          status.log_flush_p99_us=
              flush_lat->get<unsigned long long>("p99_us", 0);
          status.log_flush_p999_us=
              flush_lat->get<unsigned long long>("p999_us", 0);
          status.log_flush_max_us=
              flush_lat->get<unsigned long long>("max_us", 0);
        }

        auto sync_lat= statistics->get_child_optional("log_sync_latency");
        if (sync_lat)
        {
          status.log_sync_p50_us=
              sync_lat->get<unsigned long long>("p50_us", 0);
          status.log_sync_p99_us=
              sync_lat->get<unsigned long long>("p99_us", 0);
          status.log_sync_p999_us=
              sync_lat->get<unsigned long long>("p999_us", 0);
          status.log_sync_max_us=
              sync_lat->get<unsigned long long>("max_us", 0);
        }
      }
    }

    /* Parse flow_control_detail.wait_stats */
    auto fc_detail= root.get_child_optional("flow_control_detail");
    if (fc_detail)
    {
      auto wait_stats= fc_detail->get_child_optional("wait_stats");
      if (wait_stats)
      {
        status.flow_control_wait_p50_us=
            wait_stats->get<unsigned long long>("p50_wait_us", 0);
        status.flow_control_wait_p99_us=
            wait_stats->get<unsigned long long>("p99_wait_us", 0);
        status.flow_control_wait_p999_us=
            wait_stats->get<unsigned long long>("p999_wait_us", 0);
        status.flow_control_wait_max_us=
            wait_stats->get<unsigned long long>("max_wait_us", 0);
      }
    }

    /* Parse io_service.post_latency */
    auto io_service= root.get_child_optional("io_service");
    if (io_service)
    {
      auto post_lat= io_service->get_child_optional("post_latency");
      if (post_lat)
      {
        status.server_task_p50_us=
            post_lat->get<unsigned long long>("p50_us", 0);
        status.server_task_p99_us=
            post_lat->get<unsigned long long>("p99_us", 0);
        status.server_task_p999_us=
            post_lat->get<unsigned long long>("p999_us", 0);
        status.server_task_max_us=
            post_lat->get<unsigned long long>("max_us", 0);
      }
    }

    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft latency status: " << e.what();
  }
  return false;
}

bool parse_event_batch_status(const craft::Ptree &root,
                             Raft_event_batch_status &status)
{
  try
  {
    /* Parse craft_server.statistics.event_batch_mean and event_batch_max */
    auto craft_server= root.get_child_optional("craft_server");
    if (craft_server)
    {
      auto statistics= craft_server->get_child_optional("statistics");
      if (statistics)
      {
        status.event_batch_mean=
            statistics->get<double>("event_batch_mean", 0.0);
        status.event_batch_max=
            statistics->get<long long>("event_batch_max", 0);
      }
    }

    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse Raft event batch status: " << e.what();
  }
  return false;
}
} // namespace

void Raft_replication_server_manager::bootstrap(
    const ServerManagerStartParams &start_params, craft::Index start_position,
    const ClusterMeta &cluster_meta, BootstrapCallback cb)
{
  operation_monitor.enter();

  if (!is_process_running())
  {
    operation_monitor.leave();
    cb(craft::ErrorCode{std::make_error_code(std::errc::no_such_process)},
       "Raft server process not running", start_position);
    return;
  }

  send_bootstrap_command(
      start_params, start_position, cluster_meta,
      [cb](
          craft::ErrorCode ec, const std::string &message, craft::Index pos) {
        operation_monitor.leave();
        cb(ec, message, pos);
      });
}

void Raft_replication_server_manager::start(
    const ServerManagerStartParams &start_params, craft::Index start_position,
    CompleteCallback cb)
{
  std::string command_str;

  operation_monitor.enter();

  if (!is_process_running())
  {
    operation_monitor.leave();
    cb(craft::ErrorCode{std::make_error_code(std::errc::no_such_process)},
       "Raft server process not running");
    return;
  }

  std::ostringstream cmd;
  cmd << "START";
  cmd << " " << serialize_start_params(start_params);
  cmd << " start_position=" << start_position.get();
  cmd << "\n";

  command_str= cmd.str();

  send_command(command_str,
               [cb = std::move(cb)](
                   craft::ErrorCode ec, const std::string &message) {
                 operation_monitor.leave();
                 cb(ec, message);
               });
}

void Raft_replication_server_manager::stop(CompleteCallback cb)
{
  operation_monitor.enter();

  if (!is_process_running())
  {
    operation_monitor.leave();
    cb(craft::ErrorCode{}, ""); // Already stopped
    return;
  }

  std::string command_str= "STOP\n";

  send_command(command_str,
               [cb = std::move(cb)](
                   craft::ErrorCode ec, const std::string &message) {
                 operation_monitor.leave();
                 cb(ec, message);
               });
}

void Raft_replication_server_manager::remove_from_cluster(CompleteCallback cb)
{
  operation_monitor.enter();

  if (!is_process_running())
    {
      operation_monitor.leave();
      cb(craft::ErrorCode{}, ""); // Already stopped
      return;
    }

  std::string command_str= "REMOVE_FROM_CLUSTER\n";

  send_command(command_str,
               [cb = std::move(cb)](
                   craft::ErrorCode ec, const std::string &message) {
                 operation_monitor.leave();
                 cb(ec, message);
               });
}

void Raft_replication_server_manager::set_node_isolation(
    craft::ClusterIoService::NodeIsolation isolation)
{
  operation_monitor.enter();

  if (!is_process_running())
  {
    operation_monitor.leave();
    raft::log_warn()
        << "Cannot set node isolation: Raft server process not running";
    return;
  }

  std::ostringstream cmd;
  cmd << "SET_NODE_ISOLATION isolation=" << static_cast<int>(isolation)
      << "\n";
  std::string command_str= cmd.str();

  send_command(
      command_str, [](craft::ErrorCode ec, const std::string &message) {
        operation_monitor.leave();
        if (ec)
        {
          raft::log_warn() << "Error setting node isolation: " << ec.message()
                          << ": " << message;
        }
      });
}

void Raft_replication_server_manager::get_status()
{
  constexpr auto cache_duration= std::chrono::milliseconds(200);

  {
    std::lock_guard<std::mutex> lock(status_mutex);
    auto now= std::chrono::steady_clock::now();
    if (now - last_status_fetch_time_ < cache_duration)
    {
      return;
    }
  }

  operation_monitor.enter();

  if (!is_process_running())
  {
    raft::log_warn() << "Cannot get status: Raft server process not running";
    operation_monitor.leave();
    return;
  }

  std::string command_str= "GET_STATUS\n";

  send_command(
      command_str, [](craft::ErrorCode ec, const std::string &message) {
        SCOPE_EXIT([] { operation_monitor.leave(); });
        if (ec)
        {
          raft::log_warn() << "Error getting status: " << ec.message() << ": "
                          << message;
          return;
        }

        craft::Ptree new_status;
        try
        {
          std::istringstream json_stream{message};
          craft::read_json(json_stream, new_status);
        }
        catch (const std::exception &e)
        {
          raft::log_warn() << "Failed to parse Raft status JSON: " << e.what();
          return;
        }

        std::lock_guard<std::mutex> lock(status_mutex);
        status= std::move(new_status);
        event_store_status_valid_= false;
        flow_control_status_valid_= false;
        latency_status_valid_= false;
        last_status_fetch_time_= std::chrono::steady_clock::now();
      });
}

int Raft_replication_server_manager::set_variable(const std::string &variable_name,
                                                 const std::string &value)
{
  operation_monitor.enter();

  SCOPE_EXIT([] { operation_monitor.leave(); });

  if (!is_process_running())
  {
    raft::log_warn() << "Cannot set variable: Raft server process not running";
    return ENOTCONN;
  }

  std::ostringstream cmd;
  cmd << "SET variable=" << variable_name << " value=" << value << "\n";
  std::string command_str= cmd.str();

  if (!write_to_process(command_str))
  {
    raft::log_warn() << "Failed to write SET command to process";
    return EPIPE;
  }

  std::string response= read_from_process();
  if (response.empty())
  {
    raft::log_warn() << "No response from process for SET command";
    return ENODATA;
  }

  // Parse response: expecting "OK\n" or "ERROR: message\n"
  if (response.find("OK") == 0)
  {
    raft::log_info() << "Variable " << variable_name << " set to " << value;
    return 0;
  }
  else if (response.find("ERROR") == 0)
  {
    raft::log_warn() << "Error setting variable: " << response;
    return EINVAL;
  }
  else
  {
    raft::log_warn() << "Unexpected response from SET command: " << response;
    return EPROTO;
  }
}

int Raft_replication_server_manager::reload_ssl()
{
  operation_monitor.enter();

  SCOPE_EXIT([] { operation_monitor.leave(); });

  if (!is_process_running())
  {
    raft::log_warn()
        << "Cannot reload TLS material: Raft server process not running";
    return ENOTCONN;
  }

  if (!write_to_process("RELOAD_SSL\n"))
  {
    raft::log_warn() << "Failed to write RELOAD_SSL command to process";
    return EPIPE;
  }

  std::string response= read_from_process();
  if (response.empty())
  {
    raft::log_warn() << "No response from process for RELOAD_SSL command";
    return ENODATA;
  }

  // Parse response: expecting "OK: ..." or "ERROR: ..."
  if (response.find("OK") == 0)
  {
    return 0;
  }
  else if (response.find("ERROR") == 0)
  {
    raft::log_warn() << "Error reloading TLS material: " << response;
    return EINVAL;
  }
  else
  {
    raft::log_warn() << "Unexpected response from RELOAD_SSL command: "
                     << response;
    return EPROTO;
  }
}

int Raft_replication_server_manager::get_used_encryption_keys(
    std::vector<std::pair<long long, long long>> &out)
{
  operation_monitor.enter();
  SCOPE_EXIT([] { operation_monitor.leave(); });

  if (!is_process_running())
  {
    raft::log_warn() << "Cannot query used encryption keys: Raft server "
                        "process not running";
    return ENOTCONN;
  }

  if (!write_to_process("GET_ENCRYPTION_KEYS\n"))
  {
    raft::log_warn() << "Failed to write GET_ENCRYPTION_KEYS command";
    return EPIPE;
  }

  std::string response= read_from_process();
  if (response.empty())
  {
    raft::log_warn() << "No response for GET_ENCRYPTION_KEYS";
    return ENODATA;
  }

  if (!response.empty() && response.back() == '\n')
    response.pop_back();

  if (response.compare(0, 6, "ERROR:") == 0)
  {
    raft::log_warn() << "GET_ENCRYPTION_KEYS returned: " << response;
    return EINVAL;
  }

  // Expected: 'OK: {"used_keys":[{"key_id":<int>,"key_version":<int>}, ...]}'
  auto json_start= response.find('{');
  if (json_start == std::string::npos)
  {
    raft::log_warn() << "Unexpected GET_ENCRYPTION_KEYS response: "
                     << response;
    return EPROTO;
  }

  out.clear();
  try
  {
    craft::Ptree root;
    std::istringstream is{response.substr(json_start)};
    craft::read_json(is, root);
    auto used= root.get_child_optional("used_keys");
    if (used)
    {
      for (const auto &item : *used)
      {
        long long key_id= item.second.get<long long>("key_id");
        long long key_version= item.second.get<long long>("key_version");
        out.emplace_back(key_id, key_version);
      }
    }
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Failed to parse GET_ENCRYPTION_KEYS JSON: "
                     << e.what();
    return EPROTO;
  }
  return 0;
}

int Raft_replication_server_manager::set_encryption_key_command(
    long long key_id, long long key_version, const std::string &hex_key)
{
  operation_monitor.enter();
  SCOPE_EXIT([] { operation_monitor.leave(); });

  if (!is_process_running())
  {
    raft::log_warn() << "Cannot set encryption key: Raft server process not "
                        "running";
    return ENOTCONN;
  }

  // Build the command in a single std::string we control and can wipe. Two
  // buffers would otherwise retain the hex key beyond our reach:
  //   - std::ostringstream: its internal stringbuf is not reachable for
  //     OPENSSL_cleanse, and .str() would leave yet another copy behind. So we
  //     assemble into a reserved std::string instead (see below).
  //   - the opstream streambuf in write_to_process(): basic_pipebuf keeps an
  //     un-wipeable put-area, so we send via write_to_process_secure(), which
  //     writes straight to the pipe fd.
  // Do not log the hex key.
  const std::string key_id_str= std::to_string(key_id);
  const std::string key_version_str= std::to_string(key_version);
  constexpr const char prefix[]= "SET_ENCRYPTION_KEY key=";
  constexpr const char id_tag[]= " key_id=";
  constexpr const char ver_tag[]= " key_version=";

  std::string command_str;
  SCOPE_EXIT([&command_str] {
    if (!command_str.empty())
      OPENSSL_cleanse(&command_str[0], command_str.size());
  });
  // Reserve up front so subsequent appends never reallocate (a realloc
  // would copy the key into a new buffer and leave the old one un-wiped).
  command_str.reserve((sizeof(prefix) - 1) + hex_key.size()
                      + (sizeof(id_tag) - 1) + key_id_str.size()
                      + (sizeof(ver_tag) - 1) + key_version_str.size()
                      + 1 /* trailing newline */);
  command_str.append(prefix, sizeof(prefix) - 1);
  command_str.append(hex_key);
  command_str.append(id_tag, sizeof(id_tag) - 1);
  command_str.append(key_id_str);
  command_str.append(ver_tag, sizeof(ver_tag) - 1);
  command_str.append(key_version_str);
  command_str.push_back('\n');

  bool wrote= write_to_process_secure(command_str);
  // Wipe the single buffer that held the hex key.
  if (!command_str.empty())
  {
    OPENSSL_cleanse(&command_str[0], command_str.size());
    command_str.clear(); // skip redundant OPENSSL_cleanse() on scope exit
  }

  if (!wrote)
  {
    raft::log_warn() << "Failed to write SET_ENCRYPTION_KEY command";
    return EPIPE;
  }

  std::string response= read_from_process();
  if (!response.empty() && response.back() == '\n')
    response.pop_back();
  if (response.empty())
  {
    raft::log_warn() << "No response for SET_ENCRYPTION_KEY";
    return ENODATA;
  }

  if (response.compare(0, 2, "OK") == 0)
  {
    raft::log_info() << "Pushed encryption key (key_id=" << key_id
                     << ", key_version=" << key_version << ")";
    return 0;
  }

  raft::log_warn() << "SET_ENCRYPTION_KEY (key_id=" << key_id
                   << ", key_version=" << key_version
                   << ") returned: " << response;
  return EINVAL;
}

int Raft_replication_server_manager::set_encryption_enable_command(bool enable)
{
  operation_monitor.enter();
  SCOPE_EXIT([] { operation_monitor.leave(); });

  if (!is_process_running())
  {
    raft::log_warn() << "Cannot set encryption enable: Raft server process "
                        "not running";
    return ENOTCONN;
  }

  std::string command_str= "SET_ENCRYPTION_ENABLE enable=";
  command_str+= enable ? "1" : "0";
  command_str+= "\n";

  if (!write_to_process(command_str))
  {
    raft::log_warn() << "Failed to write SET_ENCRYPTION_ENABLE command";
    return EPIPE;
  }

  std::string response= read_from_process();
  if (!response.empty() && response.back() == '\n')
    response.pop_back();
  if (response.empty())
  {
    raft::log_warn() << "No response for SET_ENCRYPTION_ENABLE";
    return ENODATA;
  }

  if (response.compare(0, 2, "OK") == 0)
  {
    raft::log_info() << "Set encryption enable=" << (enable ? "true" : "false");
    return 0;
  }

  raft::log_warn() << "SET_ENCRYPTION_ENABLE (enable=" << (enable ? 1 : 0)
                   << ") returned: " << response;
  return EINVAL;
}

void Raft_replication_server_manager::cluster_connections_for_each(
    const std::function<bool(const Raft_cluster_connection &)> &fn)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  auto connections= status.get_child_optional("connections");
  if (!connections)
  {
    return;
  }

  for (const auto &conn : *connections)
  {
    Raft_cluster_connection connection{};
    if (!parse_connection_node(conn.second, connection))
    {
      continue;
    }

    if (!fn(connection))
    {
      break;
    }
  }
}

bool Raft_replication_server_manager::event_store_status(
    Raft_event_store_status &status_out)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  if (!event_store_status_valid_)
  {
    auto event_store= status.get_child_optional("event_store");
    if (!event_store)
    {
      return false;
    }

    Raft_event_store_status parsed{};
    if (!parse_event_store_node(*event_store, parsed))
    {
      return false;
    }

    event_store_status_= parsed;
    event_store_status_valid_= true;
  }

  status_out= event_store_status_;
  return true;
}

bool Raft_replication_server_manager::flow_control_status(
    Raft_flow_control_status &status_out)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  if (!flow_control_status_valid_)
  {
    auto flow_control= status.get_child_optional("flow_control");
    if (!flow_control)
    {
      return false;
    }

    Raft_flow_control_status parsed{};
    if (!parse_flow_control_node(*flow_control, parsed))
    {
      return false;
    }

    flow_control_status_= parsed;
    flow_control_status_valid_= true;
  }

  status_out= flow_control_status_;
  return true;
}

bool Raft_replication_server_manager::latency_status(
    Raft_server_latency_status &status_out)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  if (!latency_status_valid_)
  {
    Raft_server_latency_status parsed{};
    if (!parse_latency_status(status, parsed))
    {
      return false;
    }

    latency_status_= parsed;
    latency_status_valid_= true;
  }

  status_out= latency_status_;
  return true;
}

bool Raft_replication_server_manager::event_batch_status(
    Raft_event_batch_status &status_out)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  Raft_event_batch_status parsed{};
  if (!parse_event_batch_status(status, parsed))
  {
    return false;
  }

  status_out= parsed;
  return true;
}

void Raft_replication_server_manager::timers_for_each(
    const std::function<bool(const Raft_timer &)> &fn)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  auto timers= status.get_child_optional("timers");
  if (!timers)
  {
    return;
  }

  for (const auto &timer : *timers)
  {
    Raft_timer timer_node{};
    if (!parse_timer_node(timer.first, timer.second, timer_node))
    {
      continue;
    }

    if (!fn(timer_node))
    {
      break;
    }
  }
}

void Raft_replication_server_manager::rpc_msg_sent_for_each(
    const std::function<bool(const Raft_rpc_msg &)> &fn)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  auto rpc_stats= status.get_child_optional("rpc_stats");
  if (!rpc_stats)
  {
    return;
  }

  for (const auto &msg : *rpc_stats)
  {
    Raft_rpc_msg rpc_msg_node{};
    if (!parse_rpc_msg_node(msg.first, msg.second, rpc_msg_node))
    {
      continue;
    }

    if (!fn(rpc_msg_node))
    {
      break;
    }
  }
}

void Raft_replication_server_manager::server_instances_for_each(
    const std::function<bool(const Raft_server_instance &)> &fn)
{
  std::lock_guard<std::mutex> lock(status_mutex);
  auto craft_server= status.get_child_optional("craft_server");
  if (!craft_server)
  {
    return;
  }

  auto servers= craft_server->get_child_optional("servers");
  if (!servers)
  {
    return;
  }

  for (const auto &server : *servers)
  {
    const auto &node= server.second;
    Raft_server_instance instance;
    try
    {
      instance.id= node.get<std::string>("id", "");
      instance.next_index= node.get<long long>("next_index", 0);
      instance.match_index= node.get<long long>("match_index", 0);
      instance.min_log_index= node.get<long long>("min_log_index", 0);
      instance.address= node.get<std::string>("address", "");
      instance.leadership_priority= node.get<long long>("leadership_priority", 0);
      instance.response_latency_count=
          node.get<unsigned long long>("response_latency_count", 0);
      instance.response_latency_p50_us=
          node.get<unsigned long long>("response_latency_p50_us", 0);
      instance.response_latency_p99_us=
          node.get<unsigned long long>("response_latency_p99_us", 0);
      instance.response_latency_p999_us=
          node.get<unsigned long long>("response_latency_p999_us", 0);
      instance.response_latency_max_us=
          node.get<unsigned long long>("response_latency_max_us", 0);
    }
    catch (const std::exception &e)
    {
      raft::log_warn() << "Failed to parse server instance: " << e.what();
      continue;
    }

    if (!fn(instance))
    {
      break;
    }
  }
}

bool Raft_replication_server_manager::start_process(const std::string &data_dir)
{
  operation_monitor.enter();
  SCOPE_EXIT([] {
    DBUG_ASSERT(operation_monitor.operation_in_progress);
    operation_monitor.leave();
  });
  if (process_info_ && process_info_->running)
  {
    raft::log_info() << "Raft server process already running";
    return true;
  }

  process_info_= std::make_unique<ProcessInfo>();

  try
  {
    // Create streams for communication
    process_info_->stdin_stream= std::make_unique<boost::process::opstream>();
    process_info_->stdout_stream= std::make_unique<boost::process::ipstream>();
    process_info_->stderr_stream= std::make_unique<boost::process::ipstream>();

    auto raft_server_path= search_path("mariadb-raft-server");
    if (!raft_server_path)
    {
      raft::log_error() << "mariadb-raft-server not found in PATH";
      return false;
    }
    process_info_->child= std::make_unique<boost::process::child>(
        raft_server_path.value().string(),
        "--managed",
        std::string{"--datadir="} + data_dir,
        boost::process::std_in<*process_info_->stdin_stream,
                               boost::process::std_out> *
            process_info_->stdout_stream,
        boost::process::std_err > *process_info_->stderr_stream,
        process_info_->io_context);

    if (!process_info_->child->running())
    {
      raft::log_error() << "Failed to start mariadb-raft-server process";
      process_info_.reset();
      return false;
    }

    process_info_->running= true;

    // Start stderr reader thread
    process_info_->stderr_thread= std::thread(stderr_reader_thread);

    raft::log_info() << "mariadb-raft-server process started with PID "
                    << process_info_->child->id();
    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_error() << "Failed to start mariadb-raft-server process: " << e.what();
    process_info_.reset();
    return false;
  }
}

void Raft_replication_server_manager::stop_process()
{
  /* Ensure that there are no commands in progress */
  operation_monitor.enter();
  SCOPE_EXIT([] {
    DBUG_ASSERT(operation_monitor.operation_in_progress);
    operation_monitor.leave();
  });
  if (!process_info_ || !process_info_->running)
  {
    raft::log_info() << "Raft server process not running";
    return;
  }

  raft::log_info() << "Stopping Raft server process PID "
                  << process_info_->child->id();

  try
  {
    // First, try to send QUIT command for graceful shutdown
    if (process_info_->stdin_stream && process_info_->child->running())
    {
      write_to_process("QUIT\n");

      // Wait a bit for graceful shutdown
      bool graceful_exit = false;
      auto start_time = std::chrono::steady_clock::now();
      while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(3))
      {
        if (!process_info_->child->running())
        {
          graceful_exit = true;
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }

      if (graceful_exit)
      {
        raft::log_info() << "Raft server process exited gracefully";
      }
      else
      {
        raft::log_warn() << "Graceful shutdown timeout, sending SIGTERM";
#ifdef RAFT_SERVER_MANAGER_DEBUG
        // Print backtrace before force killing
        print_gdb_backtrace(process_info_->child->id());
#endif // RAFT_SERVER_MANAGER_DEBUG
        // boost::process::child::terminate() sends SIGKILL on POSIX, not
        // SIGTERM, so send SIGTERM directly to keep this a graceful step.
        int sigterm_pid= process_info_->child->id();
        if (kill(sigterm_pid, SIGTERM) != 0)
        {
          raft::log_warn() << "Failed to send SIGTERM to process "
                            << sigterm_pid << ": " << strerror(errno);
        }

        // Wait for SIGTERM to take effect
        bool sigterm_exit = false;
        start_time = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(2))
        {
          if (!process_info_->child->running())
          {
            sigterm_exit = true;
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        if (!sigterm_exit)
        {
          raft::log_warn()
              << "SIGTERM timeout, force killing process with SIGKILL";
          // Send SIGKILL using system call as last resort

          int pid= process_info_->child->id();
          if (kill(pid, SIGKILL) == 0)
          {
            raft::log_info() << "Sent SIGKILL to process " << pid;
          }
          else
          {
            raft::log_error() << "Failed to send SIGKILL to process " << pid
                             << ": " << strerror(errno);
          }
          process_info_->child->wait();
        }
      }
    }

    // Close stdin stream
    if (process_info_->stdin_stream)
    {
      raft_close_write_stream(*process_info_->stdin_stream);
    }

    raft::log_info() << "Raft server process stopped";
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Error stopping Raft server process: " << e.what();
  }

  // Stop stderr thread
  process_info_->running= false;
  if (process_info_->stderr_thread.joinable())
  {
    process_info_->stderr_thread.join();
  }

  process_info_.reset();
  raft_set_server_version_revision("unknown", "unknown");
}

bool Raft_replication_server_manager::is_process_running()
{
  DBUG_ASSERT(operation_monitor.operation_in_progress);
  return process_info_ && process_info_->running;
}

void Raft_replication_server_manager::send_command(const std::string &command,
                                                  CompleteCallback cb)
{
  if (!write_to_process(command))
  {
    cb(craft::ErrorCode{std::make_error_code(std::errc::broken_pipe)},
       "Failed to write command to process");
    return;
  }

  std::string response= read_from_process();
  if (response.empty())
  {
    cb(craft::ErrorCode{std::make_error_code(std::errc::no_message)},
       "No response from process");
    return;
  }

  parse_response(response, cb);
}

void Raft_replication_server_manager::send_bootstrap_command(
    const ServerManagerStartParams &start_params, craft::Index start_position,
    const ClusterMeta &cluster_meta, BootstrapCallback cb)
{
  std::ostringstream cmd;
  cmd << "BOOTSTRAP";
  cmd << " " << serialize_start_params(start_params);
  cmd << " start_position=" << start_position.get();
  cmd << " " << serialize_cluster_meta(cluster_meta);
  cmd << "\n";

  std::string command_str= cmd.str();
  LOG_DEBUG_F("raft-server-manager")
      << "Sending bootstrap command: " << command_str;

  if (!write_to_process(command_str))
  {
    cb(craft::ErrorCode{std::make_error_code(std::errc::broken_pipe)},
       "Failed to write bootstrap command to process", start_position);
    return;
  }

  std::string response= read_from_process();
  if (response.empty())
  {
    cb(craft::ErrorCode{std::make_error_code(std::errc::no_message)},
       "No response from process", start_position);
    return;
  }

  parse_bootstrap_response(response, cb);
}

void Raft_replication_server_manager::parse_response(
    const std::string &response, CompleteCallback cb)
{
  // Parse simple text response format: "OK: message" or "ERROR: message"
  std::string trimmed_response= response;
  // Remove trailing newline
  if (!trimmed_response.empty() && trimmed_response.back() == '\n')
  {
    trimmed_response.pop_back();
  }

  if (trimmed_response.substr(0, 3) == "OK:")
  {
    std::string message= trimmed_response.substr(3);
    if (!message.empty() && message[0] == ' ')
    {
      message= message.substr(1); // Remove leading space
    }
    cb(craft::ErrorCode{}, message);
  }
  else if (trimmed_response.substr(0, 6) == "ERROR:")
  {
    std::string message= trimmed_response.substr(6);
    if (!message.empty() && message[0] == ' ')
    {
      message= message.substr(1); // Remove leading space
    }
    cb(craft::ErrorCode{std::make_error_code(std::errc::operation_canceled)},
       message);
  }
  else
  {
    raft::log_warn() << "Unexpected response from process: " << trimmed_response;
    cb(craft::ErrorCode{std::make_error_code(std::errc::protocol_error)},
       trimmed_response);
  }
}

void Raft_replication_server_manager::parse_bootstrap_response(
    const std::string &response, BootstrapCallback cb)
{
  // Parse simple text response format: "OK: Bootstrap completed at position
  // 123" or "ERROR: message"
  std::string trimmed_response= response;
  // Remove trailing newline
  if (!trimmed_response.empty() && trimmed_response.back() == '\n')
  {
    trimmed_response.pop_back();
  }

  if (trimmed_response.substr(0, 3) == "OK:")
  {
    std::string message= trimmed_response.substr(3);
    if (!message.empty() && message[0] == ' ')
    {
      message= message.substr(1); // Remove leading space
    }

    // Try to extract position from message like "Bootstrap completed at
    // position 123"
    craft::Index initial_position{0};
    size_t pos_start= message.find("position ");
    if (pos_start != std::string::npos)
    {
      pos_start+= 9; // Length of "position "
      size_t pos_end= message.find_first_not_of("0123456789", pos_start);
      if (pos_end == std::string::npos)
        pos_end= message.length();

      std::string pos_str= message.substr(pos_start, pos_end - pos_start);
      if (!pos_str.empty())
      {
        initial_position= craft::Index{std::stoll(pos_str)};
      }
    }

    cb(craft::ErrorCode{}, message, initial_position);
  }
  else if (trimmed_response.substr(0, 6) == "ERROR:")
  {
    std::string message= trimmed_response.substr(6);
    if (!message.empty() && message[0] == ' ')
    {
      message= message.substr(1); // Remove leading space
    }
    cb(craft::ErrorCode{std::make_error_code(std::errc::operation_canceled)},
       message, craft::Index{0});
  }
  else
  {
    raft::log_warn() << "Unexpected response from process: " << trimmed_response;
    cb(craft::ErrorCode{std::make_error_code(std::errc::protocol_error)},
       trimmed_response, craft::Index{0});
  }
}

std::string Raft_replication_server_manager::serialize_start_params(
    const ServerManagerStartParams &params)
{
  std::ostringstream oss;
  oss << "cluster_id=" << params.cluster_id.to_string();
  oss << " own_id=" << params.own_id.to_string();
  oss << " weight=" << params.weight;
  oss << " listen_address=" << params.server_listen_address.to_string();
  oss << " advertised_address=" << params.advertised_address.to_string();
  oss << " local_address=" << params.local_address.to_string();
  oss << " cluster_name=" << params.cluster_name.data();
  oss << " log_level=" << log_level_to_string(params.log_level);
  oss << " log_filter=" << params.log_filter;
  oss << " flow_control_drift_limit=" << params.flow_control_drift_limit;
  oss << " flow_control_max_throttle_rate=" << params.flow_control_max_throttle_rate;
  oss << " log_store_file_size=" << params.event_store_file_size;
  oss << " log_store_max_memory=" << params.event_store_max_memory;
  oss << " log_store_max_size=" << params.event_store_max_size;
  oss << " raft_heartbeat_timeout=" << params.heartbeat_timeout;
  oss << " raft_follower_timeout=" << params.follower_timeout;
  oss << " raft_candidate_timeout=" << params.candidate_timeout;
  oss << " raft_max_candidate_timeout=" << params.max_candidate_timeout;
  oss << " leadership_priority=" << params.leadership_priority;
  oss << " bootstrap_seqno=" << params.bootstrap_seqno;

  // SSL/TLS parameters
  oss << " tls_mode=" << params.tls_mode;
  if (!params.ssl_key.empty())
    oss << " ssl_key=" << params.ssl_key;
  if (!params.ssl_cert.empty())
    oss << " ssl_cert=" << params.ssl_cert;
  if (!params.ssl_client_key.empty())
    oss << " ssl_client_key=" << params.ssl_client_key;
  if (!params.ssl_client_cert.empty())
    oss << " ssl_client_cert=" << params.ssl_client_cert;
  if (!params.ssl_ca.empty())
    oss << " ssl_ca=" << params.ssl_ca;
  if (!params.ssl_ca_path.empty())
    oss << " ssl_ca_path=" << params.ssl_ca_path;
  if (!params.ssl_crl.empty())
    oss << " ssl_crl=" << params.ssl_crl;
  if (!params.ssl_crl_path.empty())
    oss << " ssl_crl_path=" << params.ssl_crl_path;
  oss << " tls_version=" << params.tls_version;
  if (!params.ssl_cipher.empty())
    oss << " ssl_cipher=" << params.ssl_cipher;
  if (!params.ssl_ciphersuites.empty())
    oss << " ssl_ciphersuites=" << params.ssl_ciphersuites;
  oss << " ssl_verify_depth=" << params.ssl_verify_depth;
  oss << " ssl_verbose=" << params.ssl_verbose;
  oss << " raft_log_durability=" << params.log_durability;
  oss << " cluster_addresses=";
  for (size_t i= 0; i < params.cluster_addresses.size(); ++i)
  {
    if (i > 0)
      oss << ",";
    oss << params.cluster_addresses[i].to_string();
  }
  oss << " segment_id=" << params.segment_id.to_string();

  return oss.str();
}

std::string
Raft_replication_server_manager::serialize_cluster_meta(const ClusterMeta &meta)
{
  std::ostringstream oss;
  oss << "cluster_id=" << meta.cluster_id.to_string();
  oss << " wsrep_gtid_domain_id=" << meta.wsrep_gtid_domain_id;
  return oss.str();
}

std::string
Raft_replication_server_manager::log_level_to_string(unsigned long int log_level)
{
  switch (log_level)
  {
  case RRP_LOG_ERROR:
    return "error";
  case RRP_LOG_WARN:
    return "warn";
  case RRP_LOG_INFO:
    return "info";
  case RRP_LOG_DEBUG:
    return "debug";
  default:
    return "info"; // Default fallback
  }
}

void Raft_replication_server_manager::log_raft_server_line(
    const std::string &line)
{
  /*
    The managed raft-server process emits each log line to its stderr as
    "<level>: <message>", where <level> is one of debug/info/warn/error
    (see no_timestamp_logger_fn in the raft-server process). Parse that
    prefix and forward the message at the matching severity, so warnings
    and errors are not all rendered as [Note] in the MariaDB error log.
    Lines without a recognized prefix (e.g. assertion backtraces) are
    forwarded at info level as before.

    The startup banner, "mariadb-raft-server Version: <version> Build:
    <revision>", is also the only place the server process's own
    version and build revision are available to the plugin, so they
    are picked out here rather than adding a new query mechanism.
    Anchored on the banner's own prog name prefix so an unrelated line
    can't be mistaken for it.
  */
  static const std::string banner_marker= "mariadb-raft-server Version: ";
  static const std::string build_marker= "Build: ";
  const size_t banner_pos= line.find(banner_marker);
  if (banner_pos != std::string::npos)
  {
    const size_t build_pos= line.find(build_marker);
    if (build_pos != std::string::npos)
    {
      auto trim_trailing_whitespace= [](std::string s) {
        while (!s.empty() &&
               std::isspace(static_cast<unsigned char>(s.back())))
          s.pop_back();
        return s;
      };

      const size_t version_start= banner_pos + banner_marker.size();
      /* The version token ends at the space before " Build: ". */
      std::string version= trim_trailing_whitespace(
          line.substr(version_start, build_pos - version_start));
      std::string revision= trim_trailing_whitespace(
          line.substr(build_pos + build_marker.size()));

      if (version.empty() || revision.empty())
        raft::log_warn() << "Could not parse mariadb-raft-server version/"
                             "revision from startup banner: " << line;
      else
        raft_set_server_version_revision(version, revision);
    }
  }

  static const std::string sep= ": ";
  const size_t pos= line.find(sep);
  if (pos != std::string::npos)
  {
    const std::string level= line.substr(0, pos);
    const char *msg= line.c_str() + pos + sep.size();
    // Match the token against the level spellings produced by
    // log_level_to_string(), so the parse stays in sync with that mapping.
    if (level == log_level_to_string(RRP_LOG_ERROR))
    {
      raft::log_error() << "raft-server: " << msg;
      return;
    }
    if (level == log_level_to_string(RRP_LOG_WARN))
    {
      raft::log_warn() << "raft-server: " << msg;
      return;
    }
    if (level == log_level_to_string(RRP_LOG_INFO))
    {
      raft::log_info() << "raft-server: " << msg;
      return;
    }
    if (level == log_level_to_string(RRP_LOG_DEBUG))
    {
      raft::log_debug() << "raft-server: " << msg;
      return;
    }
  }
  raft::log_info() << "raft-server: " << line;
}

void Raft_replication_server_manager::stderr_reader_thread()
{
  std::string line;
  while (Raft_replication_server_manager::process_info_ &&
         Raft_replication_server_manager::process_info_->running)
  {
    try
    {
      if (Raft_replication_server_manager::process_info_->stderr_stream &&
          std::getline(
              *Raft_replication_server_manager::process_info_->stderr_stream,
              line))
      {
        log_raft_server_line(line);
      }
      else
      {
        // No more data available or stream closed
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }
    catch (const std::exception &e)
    {
      raft::log_warn() << "Error reading stderr: " << e.what();
      break;
    }
  }
}

bool Raft_replication_server_manager::write_to_process(const std::string &data)
{
  DBUG_ASSERT(operation_monitor.operation_in_progress);
  if (!Raft_replication_server_manager::process_info_ ||
      !Raft_replication_server_manager::process_info_->running ||
      !Raft_replication_server_manager::process_info_->stdin_stream)
  {
    raft::log_warn() << "Process not running or stdin stream not available";
    return false;
  }

  try
  {
    *Raft_replication_server_manager::process_info_->stdin_stream << data;
    Raft_replication_server_manager::process_info_->stdin_stream->flush();
    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Error writing to process: " << e.what();
    return false;
  }
}

// Write directly to the fd, bypassing the opstream's streambuf.
// basic_pipebuf keeps a std::vector<char> put-area that is never zeroed and
// is freed un-wiped, so routing key material through operator<< would leave
// a copy behind. This path leaves no copy in our address space: the only
// remaining transient copy is the kernel pipe buffer, drained by the child.
//
// Callers must ensure the opstream holds no buffered, unflushed bytes (true
// here: every write_to_process() flushes and operations are serialized by
// operation_monitor), otherwise this direct write would reorder ahead of them.
bool Raft_replication_server_manager::write_to_process_secure(
    const std::string &data)
{
  DBUG_ASSERT(operation_monitor.operation_in_progress);
  if (!Raft_replication_server_manager::process_info_ ||
      !Raft_replication_server_manager::process_info_->running ||
      !Raft_replication_server_manager::process_info_->stdin_stream)
  {
    raft::log_warn() << "Process not running or stdin stream not available";
    return false;
  }

  try
  {
    auto &pipe= Raft_replication_server_manager::process_info_->stdin_stream
                    ->pipe();
    if (!pipe.is_open())
    {
      raft::log_warn() << "stdin pipe not open";
      return false;
    }
    size_t off= 0;
    while (off < data.size())
    {
      // basic_pipe::write() retries EINTR internally and either returns a
      // (possibly short) positive count or throws -- it never returns <= 0
      // for a non-empty request, so just loop until all bytes are consumed;
      // a real failure surfaces as an exception, caught below.
      auto n= pipe.write(data.data() + off,
                         static_cast<int>(data.size() - off));
      off+= static_cast<size_t>(n);
    }
    return true;
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Error writing to process: " << e.what();
    return false;
  }
}

std::string Raft_replication_server_manager::read_from_process()
{
  DBUG_ASSERT(operation_monitor.operation_in_progress);
  if (!Raft_replication_server_manager::process_info_ ||
      !Raft_replication_server_manager::process_info_->running ||
      !Raft_replication_server_manager::process_info_->stdout_stream)
  {
    raft::log_warn() << "Process not running or stdout stream not available";
    return "";
  }

  try
  {
    std::string result;
    if (std::getline(
            *Raft_replication_server_manager::process_info_->stdout_stream,
            result))
    {
      return result + "\n"; // Add back the newline for consistency
    }
    return "";
  }
  catch (const std::exception &e)
  {
    raft::log_warn() << "Error reading from process: " << e.what();
    return "";
  }
}

// Standalone wrapper functions
bool raft_server_start_process(const char *data_dir)
{
  return Raft_replication_server_manager::start_process(data_dir ? data_dir
                                                                 : "");
}

void raft_server_stop_process() { Raft_replication_server_manager::stop_process(); }

bool raft_server_is_process_running()
{
  auto lock= Raft_replication_server_manager::get_operation_lock();
  return Raft_replication_server_manager::is_process_running();
}

void raft_server_get_status()
{
  Raft_replication_server_manager::get_status();
}

void raft_server_cluster_connections_for_each(
    const std::function<bool(const Raft_cluster_connection &)> &fn)
{
  Raft_replication_server_manager::cluster_connections_for_each(fn);
}

void raft_server_timers_for_each(
    const std::function<bool(const Raft_timer &)> &fn)
{
  Raft_replication_server_manager::timers_for_each(fn);
}

void raft_server_rpc_msg_sent_for_each(
    const std::function<bool(const Raft_rpc_msg &)> &fn)
{
  Raft_replication_server_manager::rpc_msg_sent_for_each(fn);
}

bool raft_server_event_store_status(Raft_event_store_status *status)
{
  if (!status)
  {
    return false;
  }
  return Raft_replication_server_manager::event_store_status(*status);
}

bool raft_server_flow_control_status(Raft_flow_control_status *status)
{
  if (!status)
  {
    return false;
  }
  return Raft_replication_server_manager::flow_control_status(*status);
}

bool raft_server_latency_status(Raft_server_latency_status *status)
{
  if (!status)
  {
    return false;
  }
  return Raft_replication_server_manager::latency_status(*status);
}

bool raft_server_event_batch_status(Raft_event_batch_status *status)
{
  if (!status)
  {
    return false;
  }
  return Raft_replication_server_manager::event_batch_status(*status);
}

int raft_server_set_variable(const std::string &variable_name,
                       const std::string &value)
{
  return Raft_replication_server_manager::set_variable(variable_name, value);
}

int raft_server_reload_ssl()
{
  return Raft_replication_server_manager::reload_ssl();
}

std::string Raft_replication_server_manager::get_status_json()
{
  std::lock_guard<std::mutex> lock(status_mutex);
  std::ostringstream json_stream;
  craft::write_json(json_stream, status, true);
  return json_stream.str();
}

std::string raft_server_get_status_json()
{
  return Raft_replication_server_manager::get_status_json();
}

void raft_server_instances_for_each(
    const std::function<bool(const Raft_server_instance &)> &fn)
{
  Raft_replication_server_manager::server_instances_for_each(fn);
}
