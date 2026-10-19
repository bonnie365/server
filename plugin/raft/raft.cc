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


#include <my_global.h>
#include <mysql/plugin.h>
#include <sql_class.h>
#include <sql_i_s.h>
#include "mariadb.h"
#include "violite.h"

#include <mysql/plugin_raft_replication.h>

#include <unistd.h>
#include <cstring>
#include <string>

#include "raft_service.h"
#include "raft_logger.h"
#include "raft_encryption.h"
#include "raft_tls_stream.h"

#define RAFT_SERVER_MANAGER_MINIMAL
#include "raft_server_manager.h"

#include "raft_version.h"

#include "mraft/default_ports.hpp"

/*
  MariaDB Raft System variables
 */

char *raft_node_id= 0;
uint raft_node_weight= 0;
char *raft_bind_address= 0;
unsigned int raft_sst_listen_port= 0;
unsigned int raft_server_listen_port= 0;
char *raft_data_dir= 0;
unsigned long int raft_log_level= RRP_LOG_WARN;
char* raft_log_filter= 0;
uint raft_flow_control_drift_limit= 100;
uint raft_flow_control_max_throttle_rate= 100;
uint raft_heartbeat_timeout= 1000;
uint raft_follower_timeout= 5000;
uint raft_candidate_timeout= 200;
uint raft_max_candidate_timeout= 1500;
uint raft_eviction_timeout= 15000;
uint raft_liveness_timeout= 20000;
uint raft_max_reconnect_attempts= 5;
// Poll interval (seconds) for detecting master-key rotation; see
// raft_encryption.cc. Declared extern in raft_encryption.h.
unsigned int raft_key_rotation_check_interval= 60;
int raft_leadership_priority= 0;
ulonglong raft_event_store_file_size= 128ULL * 1024 * 1024;
ulonglong raft_event_store_max_memory= 32ULL * 1024 * 1024;
ulonglong raft_event_store_max_size= 512ULL * 1024 * 1024;
ulonglong raft_applied_event_memory_limit= 128ULL * 1024 * 1024;
char *raft_segment_id= 0;

template <typename T>
static void update_var_t(const char* var_name, void* var_ptr,
                         const char* raft_name, const void *value)
{
  const T new_value= *(T *)value;
  const int error_code=
      raft_server_set_variable(raft_name, std::to_string(new_value));
  if (!error_code)
  {
    *((T *)var_ptr)= new_value;
  }
  else
  {
    raft::log_warn() << "Failed to set " << raft_name << ": error code "
                     << error_code;
    // Map error codes to appropriate MySQL errors
    switch (error_code)
    {
    case EBUSY:
      my_error(ER_LOCK_WAIT_TIMEOUT, MYF(0));
      break;
    case EINVAL:
      my_error(ER_WRONG_VALUE_FOR_VAR, MYF(0), var_name,
               std::to_string(new_value).c_str());
      break;
    default:
      my_error(ER_ERROR_WHEN_EXECUTING_COMMAND, MYF(0), "SET");
      break;
    }
  }
}

/* TODO: Validate node id */
MYSQL_SYSVAR_STR(node_id, raft_node_id,
                 PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
                 "Unique identifier for node. Human readable string "
                 "of maximum 15 ascii chars or UUID in string format. "
                 "If set to 'auto', random UUID is generated on each restart",
                 NULL, NULL, "auto");
MYSQL_SYSVAR_UINT(node_weight, raft_node_weight,
                  PLUGIN_VAR_READONLY,
                  "Node weight in quorum", NULL, NULL, 1, 1, 256, 0);
MYSQL_SYSVAR_STR(bind_address, raft_bind_address,
                 PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
                 "Local address to which the node binds its cluster "
                 "connections",
                 NULL, NULL, NULL);
MYSQL_SYSVAR_UINT(sst_listen_port, raft_sst_listen_port, PLUGIN_VAR_READONLY,
                  "Listen port for Raft SST service. This one is "
                  "used to provide a default if 'wsrep-node-address' is "
                  "autodetected", NULL, NULL, 50001,
                  0, 65535, 0);
MYSQL_SYSVAR_UINT(listen_port, raft_server_listen_port, PLUGIN_VAR_READONLY,
                  "Listen port for MariaDB Raft server. This one is "
                  "used to provide a default if 'wsrep-node-address' is "
                  "autodetected", NULL, NULL, mraft::DEFAULT_SERVER_PORT,
                  0, 65535, 0);
MYSQL_SYSVAR_STR(data_dir, raft_data_dir,
                 PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
                 "Data directory for MariaDB Raft runtime data", NULL,
                 NULL, "./");
static const char* log_level_names[]=
{
  "ERROR",
  "WARN",
  "INFO",
  "DEBUG",
  NULL
};

static TYPELIB log_level_typelib= CREATE_TYPELIB_FOR(log_level_names);

MYSQL_SYSVAR_ENUM(log_level, raft_log_level,
                 0,
                  "Message logging level",
                  NULL,
                  &update_var_log_level, RRP_LOG_INFO, &log_level_typelib);
MYSQL_SYSVAR_STR(log_filter, raft_log_filter,
                 PLUGIN_VAR_MEMALLOC,
                 "Message filter for debug level messages. Comma separated "
                 "list of strings",
                 NULL, update_var_log_level,
                 "admin,client,server,replication_service");

static void update_event_store_file_size(MYSQL_THD, struct st_mysql_sys_var *,
                                         void *var_ptr, const void *save)
{
  update_var_t<ulonglong>("raft_event_store_file_size", var_ptr,
                          "log_store_file_size", save);
}

static void update_event_store_max_memory(MYSQL_THD, struct st_mysql_sys_var *,
                                          void *var_ptr, const void *save)
{
  update_var_t<ulonglong>("raft_event_store_max_memory", var_ptr,
                          "log_store_max_memory", save);
}

static void update_event_store_max_size(MYSQL_THD, struct st_mysql_sys_var *,
                                        void *var_ptr, const void *save)
{
  update_var_t<ulonglong>("raft_event_store_max_size", var_ptr,
                          "log_store_max_size", save);
}

MYSQL_SYSVAR_ULONGLONG(
    event_store_file_size, raft_event_store_file_size, 0,
    "Maximum size of single log file in bytes",
    NULL, update_event_store_file_size, 128ULL * 1024 * 1024,
    1ULL * 1024 * 1024, 1000ULL * 1024 * 1024, 0);

MYSQL_SYSVAR_ULONGLONG(
    event_store_max_memory, raft_event_store_max_memory, 0,
    "Maximum size of in-memory event store buffer in bytes",
    NULL, update_event_store_max_memory, 32ULL * 1024 * 1024,
    1ULL * 1024 * 1024, 10000ULL * 1024 * 1024, 0);

MYSQL_SYSVAR_ULONGLONG(
    event_store_max_size, raft_event_store_max_size, 0,
    "Maximum total size of event store on disk in bytes",
    NULL, update_event_store_max_size, 512ULL * 1024 * 1024,
    1ULL * 1024 * 1024, 1000000ULL * 1024 * 1024, 0);

/* Plugin local, the raft server process is not involved, so no update
   function pushing the value to it. */
MYSQL_SYSVAR_ULONGLONG(
    applied_event_memory_limit, raft_applied_event_memory_limit, 0,
    "Maximum amount of memory in bytes used by write set payloads of "
    "replication events which have been received but not applied yet. "
    "Once the limit is exceeded, the plugin stops receiving events from "
    "the local raft server until enough events have been applied. The "
    "limit is a soft one: a single write set larger than the limit is "
    "always received. 0 disables the limit",
    NULL, NULL, 128ULL * 1024 * 1024,
    0, ULONGLONG_MAX, 0);

static void update_flow_control_drift_limit(MYSQL_THD, struct st_mysql_sys_var *,
                                            void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_flow_control_drift_limit", var_ptr,
                     "flow_control_drift_limit", save);
}

static void update_flow_control_max_throttle_rate(MYSQL_THD, struct st_mysql_sys_var *,
                                                  void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_flow_control_max_throttle_rate", var_ptr,
                     "flow_control_max_throttle_rate", save);
}

static void update_leadership_priority(MYSQL_THD, struct st_mysql_sys_var *,
                                       void *var_ptr, const void *save)
{
  update_var_t<int>("raft_leadership_priority", var_ptr,
                    "leadership_priority", save);
}

static void update_raft_heartbeat_timeout(MYSQL_THD, struct st_mysql_sys_var *,
                                          void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_heartbeat_timeout", var_ptr,
                     "raft_heartbeat_timeout", save);
}

static void update_raft_follower_timeout(MYSQL_THD, struct st_mysql_sys_var *,
                                         void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_election_timeout", var_ptr,
                     "raft_follower_timeout", save);
}

static void update_raft_candidate_timeout(MYSQL_THD, struct st_mysql_sys_var *,
                                          void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_vote_timeout", var_ptr,
                     "raft_candidate_timeout", save);
}

static void update_raft_max_candidate_timeout(MYSQL_THD, struct st_mysql_sys_var *,
                                              void *var_ptr, const void *save)
{
  update_var_t<uint>("raft_max_vote_timeout", var_ptr,
                     "raft_max_candidate_timeout", save);
}

MYSQL_SYSVAR_UINT(
    flow_control_drift_limit, raft_flow_control_drift_limit, 0,
    "Maximum index drift allowed between nodes before flow control throttling activates",
    NULL, update_flow_control_drift_limit, 100, 0, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    flow_control_max_throttle_rate, raft_flow_control_max_throttle_rate, 0,
    "Maximum request rate (requests per second) when flow control throttling is active",
    NULL, update_flow_control_max_throttle_rate, 100, 0, UINT_MAX, 0);

MYSQL_SYSVAR_INT(
    leadership_priority, raft_leadership_priority, 0,
    "Priority for the current node to become a leader",
    NULL, update_leadership_priority, 0, INT_MIN + 1, INT_MAX, 0);

MYSQL_SYSVAR_UINT(
    heartbeat_timeout, raft_heartbeat_timeout, 0,
    "Interval at which leader sends heartbeat messages (milliseconds)",
    NULL, update_raft_heartbeat_timeout, 1000, 100, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    election_timeout, raft_follower_timeout, 0,
    "Time follower waits without leader messages before starting election (milliseconds)",
    NULL, update_raft_follower_timeout, 5000, 500, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    vote_timeout, raft_candidate_timeout, 0,
    "Time candidate waits for a majority of granted votes during election "
    "(milliseconds). Uses exponential backoff up to raft_max_vote_timeout",
    NULL, update_raft_candidate_timeout, 200, 100, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    max_vote_timeout, raft_max_candidate_timeout, 0,
    "Upper bound for raft_vote_timeout after exponential backoff (milliseconds)",
    NULL, update_raft_max_candidate_timeout, 1500, 100, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    eviction_timeout, raft_eviction_timeout, PLUGIN_VAR_READONLY,
    "Timeout after which replication service session is considered "
    "expired if there is no activity. If the node cannot communicate "
    "with the leader within this time period, it will be evicted from "
    "the cluster by the leader (milliseconds)",
    NULL, NULL, 15000, 1000, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    liveness_timeout, raft_liveness_timeout, PLUGIN_VAR_READONLY,
    "Timeout after which the node is considered unresponsive. If no "
    "replication events appear in the log within this period, the "
    "node moves to non-primary state (milliseconds)",
    NULL, NULL, 20000, 1000, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    max_reconnect_attempts, raft_max_reconnect_attempts, PLUGIN_VAR_READONLY,
    "Number of attempts to reconnect to the cluster after ending up in "
    "non-primary state",
    NULL, NULL, 5, 1, UINT_MAX, 0);

MYSQL_SYSVAR_UINT(
    key_rotation_check_interval, raft_key_rotation_check_interval, 0,
    "Interval in seconds at which the plugin checks for binary-log master-key "
    "rotation and pushes an updated key to the Raft server. Effective only "
    "when encrypt_binlog is enabled",
    NULL, NULL, 60, 1, UINT_MAX, 0);

/* TLS/SSL configuration, defined in raft_tls_stream.cc */

/* Order matches raft_tls_modes in raft_tls_stream.cc. */
static const char *raft_tls_mode_names[]=
{
  "DISABLED",
  "ENCRYPT",
  "VERIFY_CA",
  0
};

TYPELIB raft_tls_mode_typelib= CREATE_TYPELIB_FOR(raft_tls_mode_names);

MYSQL_SYSVAR_ENUM(tls_mode, raft_tls_mode,
    PLUGIN_VAR_READONLY,
    "Protection of raft cluster connections: DISABLED (plaintext), "
    "ENCRYPT (TLS, peer not authenticated) or VERIFY_CA (TLS, peer "
    "certificate validated against raft_ssl_ca or raft_ssl_capath)",
    NULL, NULL, 2 /* VERIFY_CA see above raft_tls_mode_names,
                     and scan_raft_opts() in sql/wsrep_sst.cc */,
    &raft_tls_mode_typelib);

MYSQL_SYSVAR_STR(ssl_key, raft_ssl_key,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to SSL private key file in PEM format",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_cert, raft_ssl_cert,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to SSL certificate file in PEM format",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_client_key, raft_ssl_client_key,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to the private key file in PEM format for raft_ssl_client_cert",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_client_cert, raft_ssl_client_cert,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to the certificate file in PEM format presented on connections "
    "this node initiates. When neither this nor raft_ssl_client_key is "
    "set, raft_ssl_cert serves both roles",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_ca, raft_ssl_ca,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to CA certificate file in PEM format",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_capath, raft_ssl_capath,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to directory containing CA certificate files",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_cipher, raft_ssl_cipher,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "OpenSSL cipher list for TLS 1.2 and below",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_crl, raft_ssl_crl,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Revocation list file",
    NULL, NULL, NULL);

MYSQL_SYSVAR_STR(ssl_crlpath, raft_ssl_crlpath,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "Path to directory containing revocation files",
    NULL, NULL, NULL);

/* See sql/sys_vars.cc */
static const char *raft_tls_version_names[]=
{
  "TLSv1.0",
  "TLSv1.1",
  "TLSv1.2",
  "TLSv1.3",
  0
};

TYPELIB raft_tls_version_typelib= CREATE_TYPELIB_FOR(raft_tls_version_names);

MYSQL_SYSVAR_SET(tls_version, raft_tls_version,
    PLUGIN_VAR_READONLY,
    "Comma separated list of allowed TLS protocol versions",
    NULL, NULL, (VIO_TLSv1_2 | VIO_TLSv1_3),
    &raft_tls_version_typelib);

MYSQL_SYSVAR_STR(ssl_ciphersuites, raft_ssl_ciphersuites,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
    "List of permitted TLS 1.3 ciphersuites",
    NULL, NULL, NULL);

MYSQL_SYSVAR_UINT(ssl_verify_depth, raft_ssl_verify_depth,
    PLUGIN_VAR_READONLY,
    "Maximum depth for certificate verification",
    NULL, NULL, 9, 0, 4294967295U, 0);

MYSQL_SYSVAR_UINT(ssl_verbose, raft_ssl_verbose,
    PLUGIN_VAR_READONLY,
    "Enable verbose logging for SSL context initialization",
    NULL, NULL, 0, 0, 2, 0);

/* Log durability levels */
enum raft_log_durability_t {
  RAFT_LOG_DURABILITY_FLUSH= 0,
  RAFT_LOG_DURABILITY_SYNC= 1
};

const char* raft_log_durability_names[]= {
  "FLUSH",
  "SYNC",
  NULL
};

static TYPELIB log_durability_typelib= CREATE_TYPELIB_FOR(raft_log_durability_names);

ulong raft_log_durability= RAFT_LOG_DURABILITY_FLUSH;

MYSQL_SYSVAR_ENUM(log_durability, raft_log_durability,
    PLUGIN_VAR_READONLY,
    "Raft event log durability level: FLUSH, or SYNC",
    NULL, NULL, RAFT_LOG_DURABILITY_FLUSH,
    &log_durability_typelib);

MYSQL_SYSVAR_STR(segment_id, raft_segment_id,
    PLUGIN_VAR_READONLY | PLUGIN_VAR_MEMALLOC,
   "Node segment_id that identifies its datacenter. Human readable string "
   "of maximum 15 ascii chars or UUID in string format. "
   "Default value nullptr indicates no segmentation",
   NULL, NULL, NULL);

static struct st_mysql_sys_var *raft_system_variables[]= {
    MYSQL_SYSVAR(node_id),
    MYSQL_SYSVAR(node_weight),
    MYSQL_SYSVAR(bind_address),
    MYSQL_SYSVAR(sst_listen_port),
    MYSQL_SYSVAR(listen_port),
    MYSQL_SYSVAR(data_dir),
    MYSQL_SYSVAR(log_level),
    MYSQL_SYSVAR(log_filter),
    MYSQL_SYSVAR(flow_control_drift_limit),
    MYSQL_SYSVAR(flow_control_max_throttle_rate),
    MYSQL_SYSVAR(event_store_file_size),
    MYSQL_SYSVAR(event_store_max_memory),
    MYSQL_SYSVAR(event_store_max_size),
    MYSQL_SYSVAR(applied_event_memory_limit),
    MYSQL_SYSVAR(heartbeat_timeout),
    MYSQL_SYSVAR(election_timeout),
    MYSQL_SYSVAR(vote_timeout),
    MYSQL_SYSVAR(max_vote_timeout),
    MYSQL_SYSVAR(eviction_timeout),
    MYSQL_SYSVAR(liveness_timeout),
    MYSQL_SYSVAR(max_reconnect_attempts),
    MYSQL_SYSVAR(key_rotation_check_interval),
    MYSQL_SYSVAR(leadership_priority),
    /* Note: If more SSL parametes are added, don't forget to update
     * scan_raft_ssl_opts() in wsrep_sst.cc */
    MYSQL_SYSVAR(tls_mode),
    MYSQL_SYSVAR(ssl_key),
    MYSQL_SYSVAR(ssl_cert),
    MYSQL_SYSVAR(ssl_client_key),
    MYSQL_SYSVAR(ssl_client_cert),
    MYSQL_SYSVAR(ssl_ca),
    MYSQL_SYSVAR(ssl_capath),
    MYSQL_SYSVAR(ssl_cipher),
    MYSQL_SYSVAR(ssl_crl),
    MYSQL_SYSVAR(ssl_crlpath),
    MYSQL_SYSVAR(tls_version),
    MYSQL_SYSVAR(ssl_ciphersuites),
    MYSQL_SYSVAR(ssl_verify_depth),
    MYSQL_SYSVAR(ssl_verbose),
    MYSQL_SYSVAR(log_durability),
    MYSQL_SYSVAR(segment_id),
    nullptr};

static int show_current_leader(THD *thd, struct st_mysql_show_var *var,
                               void *buf, struct system_status_var *,
                              enum enum_var_type)
{
  raft_get_current_leader_node_id((char*)buf, SHOW_VAR_FUNC_BUFF_SIZE);
  var->type= SHOW_CHAR;
  var->value= buf;
  return 0;
}

static int show_current_leader_term(THD *thd, struct st_mysql_show_var *var,
                                   void *buf, struct system_status_var *,
                                   enum enum_var_type)
{
  *(long long*)buf= raft_get_current_leader_term();
  var->type= SHOW_LONGLONG;
  var->value= buf;
  return 0;
}

static int show_node_id(MYSQL_THD, struct st_mysql_show_var *var, void *buf,
                        struct system_status_var *, enum enum_var_type)
{
  raft_get_node_id((char*)buf, SHOW_VAR_FUNC_BUFF_SIZE);
  var->type= SHOW_CHAR;
  var->value= buf;
  return 0;
}

static int show_segment_id(MYSQL_THD, struct st_mysql_show_var *var, void *buf,
                        struct system_status_var *, enum enum_var_type)
{
  raft_get_segment_id((char*)buf, SHOW_VAR_FUNC_BUFF_SIZE);
  var->type= SHOW_CHAR;
  var->value= buf;
  return 0;
}

static int show_server_version(MYSQL_THD, struct st_mysql_show_var *var,
                        void *buf, struct system_status_var *, enum enum_var_type)
{
  raft_get_server_version((char*)buf, SHOW_VAR_FUNC_BUFF_SIZE);
  var->type= SHOW_CHAR;
  var->value= buf;
  return 0;
}

static int show_server_revision(MYSQL_THD, struct st_mysql_show_var *var,
                        void *buf, struct system_status_var *, enum enum_var_type)
{
  raft_get_server_revision((char*)buf, SHOW_VAR_FUNC_BUFF_SIZE);
  var->type= SHOW_CHAR;
  var->value= buf;
  return 0;
}

static void refresh_flow_control_status()
{
  if (!raft_server_is_process_running())
  {
    raft_flow_control_status= {};
    raft_status.flow_control_queue_length= 0;
    raft_status.flow_control_last_committed_drift= 0;
    raft_status.flow_control_active= 0;
    return;
  }

  raft_server_get_status();
  if (!raft_server_flow_control_status(&raft_flow_control_status))
  {
    raft_flow_control_status= {};
    raft_status.flow_control_queue_length= 0;
    raft_status.flow_control_last_committed_drift= 0;
    raft_status.flow_control_requested= 0;
    raft_status.flow_control_active= 0;
    return;
  }

  raft_status.flow_control_queue_length= raft_flow_control_status.queue_length;
  raft_status.flow_control_last_committed_drift=
      raft_flow_control_status.last_committed_drift;
  raft_status.flow_control_requested= raft_flow_control_status.num_requested;
  raft_status.flow_control_active= raft_flow_control_status.active ? 1 : 0;
}

static int show_flow_control_active(MYSQL_THD, struct st_mysql_show_var *var,
                                    void *, struct system_status_var *,
                                    enum enum_var_type)
{
  refresh_flow_control_status();
  var->type= SHOW_BOOL;
  var->value= &raft_status.flow_control_active;
  return 0;
}

static int show_flow_control_requested(MYSQL_THD, struct st_mysql_show_var *var,
                                       void *, struct system_status_var *,
                                       enum enum_var_type)
{
  refresh_flow_control_status();
  var->type= SHOW_SLONGLONG;
  var->value= &raft_status.flow_control_requested;
  return 0;
}

static int show_flow_control_queue_length(MYSQL_THD,
                                          struct st_mysql_show_var *var,
                                          void *, struct system_status_var *,
                                          enum enum_var_type)
{
  refresh_flow_control_status();
  var->type= SHOW_SLONGLONG;
  var->value= &raft_status.flow_control_queue_length;
  return 0;
}

static int show_flow_control_last_committed_drift(
    MYSQL_THD, struct st_mysql_show_var *var, void *,
    struct system_status_var *, enum enum_var_type)
{
  refresh_flow_control_status();
  var->type= SHOW_SLONGLONG;
  var->value= &raft_status.flow_control_last_committed_drift;
  return 0;
}

static void refresh_event_store_status()
{
  if (!raft_server_is_process_running())
  {
    raft_event_store_status= {};
    return;
  }

  raft_server_get_status();
  if (!raft_server_event_store_status(&raft_event_store_status))
  {
    raft_event_store_status= {};
  }
}

static int show_event_store_disk_total_bytes(MYSQL_THD, struct st_mysql_show_var *var,
                                             void *, struct system_status_var *,
                                             enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_ULONGLONG;
  var->value= const_cast<unsigned long long*>(&raft_event_store_status.disk_total_bytes);
  return 0;
}

static int show_event_store_disk_bytes_read(MYSQL_THD, struct st_mysql_show_var *var,
                                            void *, struct system_status_var *,
                                            enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_ULONGLONG;
  var->value= const_cast<unsigned long long*>(&raft_event_store_status.disk_bytes_read);
  return 0;
}

static int show_event_store_disk_bytes_written(MYSQL_THD, struct st_mysql_show_var *var,
                                               void *, struct system_status_var *,
                                               enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_ULONGLONG;
  var->value= const_cast<unsigned long long*>(&raft_event_store_status.disk_bytes_written);
  return 0;
}

static int show_event_store_memory_bytes(MYSQL_THD, struct st_mysql_show_var *var,
                                         void *, struct system_status_var *,
                                         enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_ULONGLONG;
  var->value= const_cast<unsigned long long*>(&raft_event_store_status.memory_bytes);
  return 0;
}

static int show_event_store_first_index(MYSQL_THD, struct st_mysql_show_var *var,
                                        void *, struct system_status_var *,
                                        enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_LONGLONG;
  var->value= const_cast<long long*>(&raft_event_store_status.first_index);
  return 0;
}

static int show_event_store_last_index(MYSQL_THD, struct st_mysql_show_var *var,
                                       void *, struct system_status_var *,
                                       enum enum_var_type)
{
  refresh_event_store_status();
  var->type= SHOW_LONGLONG;
  var->value= const_cast<long long*>(&raft_event_store_status.last_index);
  return 0;
}

static int show_event_batch_mean(MYSQL_THD, struct st_mysql_show_var *var,
                                 void *, struct system_status_var *,
                                 enum enum_var_type)
{
  raft_server_get_status();
  raft_server_event_batch_status(&raft_event_batch_status_data);
  var->type= SHOW_DOUBLE;
  var->value=
      const_cast<double *>(&raft_event_batch_status_data.event_batch_mean);
  return 0;
}

static int show_event_batch_max(MYSQL_THD, struct st_mysql_show_var *var,
                                void *, struct system_status_var *,
                                enum enum_var_type)
{
  raft_server_get_status();
  raft_server_event_batch_status(&raft_event_batch_status_data);
  var->type= SHOW_SLONGLONG;
  var->value=
      const_cast<long long *>(&raft_event_batch_status_data.event_batch_max);
  return 0;
}

/* Applied event memory counters. The values live in atomics which cannot be
   handed out to SHOW STATUS directly, so they are copied into a plain buffer
   per call. */
static int show_applied_event_memory_var(
    const std::atomic<unsigned long long> &value,
    struct st_mysql_show_var *var, void *buf)
{
  *(unsigned long long *) buf= value.load(std::memory_order_relaxed);
  var->type= SHOW_ULONGLONG;
  var->value= buf;
  return 0;
}

static int show_applied_event_bytes(MYSQL_THD, struct st_mysql_show_var *var,
                                    void *buf, struct system_status_var *,
                                    enum enum_var_type)
{
  return show_applied_event_memory_var(raft_applied_event_memory_status.bytes,
                                       var, buf);
}

static int show_applied_event_bytes_max(MYSQL_THD,
                                        struct st_mysql_show_var *var,
                                        void *buf, struct system_status_var *,
                                        enum enum_var_type)
{
  return show_applied_event_memory_var(
      raft_applied_event_memory_status.bytes_max, var, buf);
}

static int show_applied_event_count(MYSQL_THD, struct st_mysql_show_var *var,
                                    void *buf, struct system_status_var *,
                                    enum enum_var_type)
{
  return show_applied_event_memory_var(raft_applied_event_memory_status.events,
                                       var, buf);
}

static int show_applied_event_memory_paused(MYSQL_THD,
                                            struct st_mysql_show_var *var,
                                            void *buf,
                                            struct system_status_var *,
                                            enum enum_var_type)
{
  return show_applied_event_memory_var(raft_applied_event_memory_status.paused,
                                       var, buf);
}

static int show_applied_event_memory_pauses(MYSQL_THD,
                                            struct st_mysql_show_var *var,
                                            void *buf,
                                            struct system_status_var *,
                                            enum enum_var_type)
{
  return show_applied_event_memory_var(raft_applied_event_memory_status.pauses,
                                       var, buf);
}

static struct st_mysql_show_var raft_status_variables[]= {
    {"CURRENT_LOG_INDEX", &raft_status.current_log_index, SHOW_SLONGLONG},
    SHOW_FUNC_ENTRY("SERVER_VERSION", &show_server_version),
    SHOW_FUNC_ENTRY("SERVER_REVISION", &show_server_revision),
    SHOW_FUNC_ENTRY("APPLIED_EVENT_BYTES", &show_applied_event_bytes),
    SHOW_FUNC_ENTRY("APPLIED_EVENT_BYTES_MAX", &show_applied_event_bytes_max),
    SHOW_FUNC_ENTRY("APPLIED_EVENT_COUNT", &show_applied_event_count),
    SHOW_FUNC_ENTRY("APPLIED_EVENT_MEMORY_PAUSED",
                    &show_applied_event_memory_paused),
    SHOW_FUNC_ENTRY("APPLIED_EVENT_MEMORY_PAUSES",
                    &show_applied_event_memory_pauses),
    SHOW_FUNC_ENTRY("FLOW_CONTROL_ACTIVE", &show_flow_control_active),
    SHOW_FUNC_ENTRY("FLOW_CONTROL_REQUESTED", &show_flow_control_requested),
    SHOW_FUNC_ENTRY("FLOW_CONTROL_QUEUE_LENGTH",
                    &show_flow_control_queue_length),
    SHOW_FUNC_ENTRY("FLOW_CONTROL_LAST_COMMITTED_DRIFT",
                    &show_flow_control_last_committed_drift),
    SHOW_FUNC_ENTRY("NODE_ID", &show_node_id),
    SHOW_FUNC_ENTRY("EVENT_STORE_DISK_TOTAL_BYTES",
                    &show_event_store_disk_total_bytes),
    SHOW_FUNC_ENTRY("EVENT_STORE_DISK_BYTES_READ",
                    &show_event_store_disk_bytes_read),
    SHOW_FUNC_ENTRY("EVENT_STORE_DISK_BYTES_WRITTEN",
                    &show_event_store_disk_bytes_written),
    SHOW_FUNC_ENTRY("EVENT_STORE_MEMORY_BYTES",
                    &show_event_store_memory_bytes),
    SHOW_FUNC_ENTRY("EVENT_STORE_FIRST_INDEX",
                    &show_event_store_first_index),
    SHOW_FUNC_ENTRY("EVENT_STORE_LAST_INDEX",
                    &show_event_store_last_index),
    SHOW_FUNC_ENTRY("CURRENT_LEADER_NODE_ID", &show_current_leader),
    SHOW_FUNC_ENTRY("CURRENT_LEADER_TERM", &show_current_leader_term),
    SHOW_FUNC_ENTRY("EVENT_BATCH_MEAN", &show_event_batch_mean),
    SHOW_FUNC_ENTRY("EVENT_BATCH_MAX", &show_event_batch_max),
    SHOW_FUNC_ENTRY("SEGMENT_ID", &show_segment_id),
    {nullptr, nullptr, SHOW_UNDEF}};

int raft_init(void *)
{
  raft_log_tls_mode();

  if (!raft_check_tls_config()) {
    return 1; // Configuration cannot deliver the TLS mode
  }

  if (!raft_server_start_process(raft_data_dir)) {
    return 1; // Failed to start mariadb-raft-server process
  }
  // Push any master encryption keys the just-started server needs to open
  // its existing logfiles, plus the current binlog key if encrypt_binlog is
  // ON. Must happen before any BOOTSTRAP/START command is sent.
  if (!raft_setup_encryption_keys()) {
    raft_server_stop_process();
    return 1;
  }
  // Start polling for master-key rotation so the current key stays pushed to
  // the Raft server at runtime (no-op unless encrypt_binlog is enabled).
  if (!raft_start_key_rotation_poll()) {
    raft_server_stop_process();
    return 1;
  }
  return 0;
}

/* FLUSH SSL. The raft server process holds contexts of its own. It
   reloads only material that the plugin accepted. */
static int raft_reload_ssl_handler(void)
{
  /* Nothing to reload, and FLUSH SSL must not fail on a cluster that does
     not use TLS. */
  if (raft_resolve_tls_mode() == craft::TlsMode::disabled)
  {
    raft::log_info() << "FLUSH SSL: raft_tls_mode is 'disabled', so cluster "
                        "connections have no TLS material to reload";
    return 0;
  }

  if (!raft_reload_ssl())
    return 1;

  if (const int error= raft_server_reload_ssl())
  {
    raft::log_error() << "Failed to reload TLS material in the raft server "
                         "process: error code " << error;
    return 1;
  }
  return 0;
}

int raft_deinit(void *p)
{
  // Stop the poll before the Raft server process so it does not push to a
  // stopped server.
  raft_stop_key_rotation_poll();
  raft_server_stop_process();
  raft_release_tls_material();
  return 0;
}

/* Replication plugin. */
struct st_mysql_raft_replication raft_plugin= {
    MYSQL_RAFT_REPLICATION_INTERFACE_VERSION,
    raft_init,
    raft_deinit,
    raft_run,
    raft_connect,
    raft_disconnect,
    raft_sync_wait,
    raft_error_on_apply,
    raft_certify,
    raft_release_committed,
    raft_desync,
    raft_resync,
    raft_pause,
    raft_resume,
    raft_sst_sent,
    raft_set_node_isolation,
    raft_reload_ssl_handler};

/* Certification failures information schema. */
static struct st_mysql_information_schema raft_cert_failures_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_cert_failures_fields[]=
{
  Column("VICTIM_NODE_ID", Varchar(36), NOT_NULL),
  Column("VICTIM_LOG_INDEX", SLonglong(18), NOT_NULL),
  Column("VICTIM_KEY_PATH", Longtext(512), NOT_NULL),
  Column("GRANTED_KEY_PATH", Longtext(512), NOT_NULL),
  Column("ANNOTATION", Longtext(256), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_cert_failures_fill_table(THD *thd, TABLE_LIST *tables,
                                        COND *cond)
{
  TABLE *table= tables->table;
  raft_cert_failures_for_each([thd, table](const Raft_cert_failure &failure) {
    table->field[0]->store(failure.victim_node_id.c_str(),
                           failure.victim_node_id.size(), system_charset_info);
    table->field[1]->store(failure.victim_log_index);
    table->field[2]->store(failure.victim_key_path.c_str(),
                           failure.victim_key_path.size(),
                           system_charset_info);
    table->field[3]->store(failure.granted_key_path.c_str(),
                           failure.granted_key_path.size(),
                           system_charset_info);
    table->field[4]->store(failure.annot.c_str(), failure.annot.size(),
                           system_charset_info);
    if (schema_table_store_record(thd, table) != 0)
    {
      return false;
    }
    return true;
  });
  return 0;
}

static int raft_cert_failures_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_cert_failures_fields;
  schema->fill_table= raft_cert_failures_fill_table;
  return 0;
}

/* Latency statistics information schema. */
static struct st_mysql_information_schema raft_latency_stats_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_latency_stats_fields[]=
{
  Column("NAME", Varchar(64), NOT_NULL),
  Column("P50_US", ULonglong(18), NOT_NULL),
  Column("P99_US", ULonglong(18), NOT_NULL),
  Column("P999_US", ULonglong(18), NOT_NULL),
  Column("MAX_US", ULonglong(18), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_latency_stats_fill_table(THD *thd, TABLE_LIST *tables,
                                         COND *cond)
{
  TABLE *table= tables->table;

  auto store_row= [thd, table](const char *name,
                               unsigned long long p50,
                               unsigned long long p99,
                               unsigned long long p999,
                               unsigned long long max_val) {
    table->field[0]->store(name, strlen(name), system_charset_info);
    table->field[1]->store(p50);
    table->field[2]->store(p99);
    table->field[3]->store(p999);
    table->field[4]->store(max_val);
    return schema_table_store_record(thd, table) == 0;
  };

  /* Write set latency (plugin-side) */
  auto ws_status= raft_get_local_write_set_latency_status();
  if (!store_row("local_write_set", ws_status.p50_us, ws_status.p99_us,
                 ws_status.p999_us, ws_status.max_us))
    return 1;

  /* Apply latency (plugin-side) */
  auto apply_status= raft_get_apply_latency_status();
  if (!store_row("apply", apply_status.p50_us, apply_status.p99_us,
                 apply_status.p999_us, apply_status.max_us))
    return 1;

  /* Server-side latencies */
  raft_server_get_status();
  Raft_server_latency_status server_status{};
  raft_server_latency_status(&server_status);

  if (!store_row("certification", server_status.certification_p50_us,
                 server_status.certification_p99_us,
                 server_status.certification_p999_us,
                 server_status.certification_max_us))
    return 1;

  if (!store_row("log_write", server_status.log_write_p50_us,
                 server_status.log_write_p99_us,
                 server_status.log_write_p999_us,
                 server_status.log_write_max_us))
    return 1;

  if (!store_row("log_flush", server_status.log_flush_p50_us,
                 server_status.log_flush_p99_us,
                 server_status.log_flush_p999_us,
                 server_status.log_flush_max_us))
    return 1;

  if (!store_row("log_sync", server_status.log_sync_p50_us,
                 server_status.log_sync_p99_us,
                 server_status.log_sync_p999_us,
                 server_status.log_sync_max_us))
    return 1;

  if (!store_row("flow_control_wait", server_status.flow_control_wait_p50_us,
                 server_status.flow_control_wait_p99_us,
                 server_status.flow_control_wait_p999_us,
                 server_status.flow_control_wait_max_us))
    return 1;

  if (!store_row("server_task", server_status.server_task_p50_us,
                 server_status.server_task_p99_us,
                 server_status.server_task_p999_us,
                 server_status.server_task_max_us))
    return 1;

  return 0;
}

static int raft_latency_stats_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_latency_stats_fields;
  schema->fill_table= raft_latency_stats_fill_table;
  return 0;
}

/* Cluster connections information schema. */
static struct st_mysql_information_schema raft_cluster_connections_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_cluster_connections_fields[]=
{
  Column("ID", SLonglong(18), NOT_NULL),
  Column("LOCAL_ENDPOINT", Longtext(512), NOT_NULL),
  Column("REMOTE_ENDPOINT", Longtext(512), NOT_NULL),
  Column("SEND_BUFFER_SIZE", SLonglong(18), NOT_NULL),
  Column("SCOPE", Varchar(8), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_cluster_connections_fill_table(THD *thd, TABLE_LIST *tables,
                                              COND *cond)
{
  TABLE *table= tables->table;
  auto store_conn= [thd, table](const Raft_cluster_connection &conn,
                                LEX_CSTRING scope) {
    table->field[0]->store(conn.id);
    table->field[1]->store(conn.local_endpoint.c_str(),
                           conn.local_endpoint.size(), system_charset_info);
    table->field[2]->store(conn.remote_endpoint.c_str(),
                           conn.remote_endpoint.size(), system_charset_info);
    table->field[3]->store(conn.send_buffer_size);
    table->field[4]->store(scope.str, scope.length, system_charset_info);
    return schema_table_store_record(thd, table) == 0;
  };
  raft_cluster_connections_for_each([&store_conn](
                                       const Raft_cluster_connection &conn) {
    return store_conn(conn, {STRING_WITH_LEN("plugin")});
  });
  raft_server_get_status();
  raft_server_cluster_connections_for_each([&store_conn](
                                       const Raft_cluster_connection &conn) {
    return store_conn(conn, {STRING_WITH_LEN("server")});
  });

  return 0;
}

static int raft_cluster_connections_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_cluster_connections_fields;
  schema->fill_table= raft_cluster_connections_fill_table;
  return 0;
}


/* Timers information schema. */
static struct st_mysql_information_schema raft_timers_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_timers_fields[]=
{
  Column("NAME", Longtext(128), NOT_NULL),
  Column("EXPIRES_FROM_NOW_US", SLonglong(18), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_timers_fill_table(THD *thd, TABLE_LIST *tables,
                                              COND *cond)
{
  TABLE *table= tables->table;
  auto store_timer= [thd, table](const Raft_timer &timer) {
    table->field[0]->store(timer.name.c_str(),
                           timer.name.size(), system_charset_info);
    const long long expires_from_now=
        std::chrono::duration_cast<std::chrono::microseconds>(
            timer.expires_at - std::chrono::steady_clock::now())
            .count();
    table->field[1]->store(expires_from_now);
    return schema_table_store_record(thd, table) == 0;
  };
  raft_timers_for_each(store_timer);
  raft_server_get_status();
  raft_server_timers_for_each(store_timer);
  return 0;
}

static int raft_timers_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_timers_fields;
  schema->fill_table= raft_timers_fill_table;
  return 0;
}

/* Rpc sent information schema. */
static struct st_mysql_information_schema raft_rpc_sent_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_rpc_sent_fields[]=
{
  Column("MESSAGE_TYPE", Longtext(8), NOT_NULL),
  Column("MESSAGE_COUNT", ULonglong(18), NOT_NULL),
  Column("BYTES_TRANSFERRED", ULonglong(18), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_rpc_sent_fill_table(THD *thd, TABLE_LIST *tables, COND *cond)
{
  TABLE *table= tables->table;
  auto store_msg= [thd, table](const Raft_rpc_msg &msg) {
    table->field[0]->store(msg.type.c_str(), msg.type.size(),
                           system_charset_info);
    table->field[1]->store(msg.count);
    table->field[2]->store(msg.bytes_transferred);
    return schema_table_store_record(thd, table) == 0;
  };
  raft_rpc_msg_sent_for_each(store_msg);
  raft_server_get_status();
  raft_server_rpc_msg_sent_for_each(store_msg);
  return 0;
}

static int raft_rpc_sent_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_rpc_sent_fields;
  schema->fill_table= raft_rpc_sent_fill_table;
  return 0;
}

/* Server instances information schema. */
static struct st_mysql_information_schema raft_server_instances_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_server_instances_fields[]=
{
  Column("ID", Varchar(64), NOT_NULL),
  Column("ADDRESS", Varchar(256), NOT_NULL),
  Column("LEADERSHIP_PRIORITY", SLonglong(18), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_server_instances_fill_table(THD *thd, TABLE_LIST *tables,
                                            COND *cond)
{
  TABLE *table= tables->table;
  raft_server_get_status();
  raft_server_instances_for_each([thd, table](
                                     const Raft_server_instance &inst) {
    table->field[0]->store(inst.id.c_str(), inst.id.size(),
                           system_charset_info);
    table->field[1]->store(inst.address.c_str(), inst.address.size(),
                           system_charset_info);
    table->field[2]->store(inst.leadership_priority);
    if (schema_table_store_record(thd, table) != 0)
    {
      return false;
    }
    return true;
  });

  return 0;
}

static int raft_server_instances_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_server_instances_fields;
  schema->fill_table= raft_server_instances_fill_table;
  return 0;
}

/* Follower info information schema. */
static struct st_mysql_information_schema raft_follower_info_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_follower_info_fields[]=
{
  Column("ID", Varchar(64), NOT_NULL),
  Column("NEXT_INDEX", SLonglong(18), NOT_NULL),
  Column("MATCH_INDEX", SLonglong(18), NOT_NULL),
  Column("MIN_LOG_INDEX", SLonglong(18), NOT_NULL),
  Column("RESPONSE_LATENCY_COUNT", ULonglong(18), NOT_NULL),
  Column("RESPONSE_LATENCY_P50_US", ULonglong(18), NOT_NULL),
  Column("RESPONSE_LATENCY_P99_US", ULonglong(18), NOT_NULL),
  Column("RESPONSE_LATENCY_P999_US", ULonglong(18), NOT_NULL),
  Column("RESPONSE_LATENCY_MAX_US", ULonglong(18), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_follower_info_fill_table(THD *thd, TABLE_LIST *tables,
                                         COND *cond)
{
  TABLE *table= tables->table;
  raft_server_get_status();
  raft_server_instances_for_each([thd, table](
                                     const Raft_server_instance &inst) {
    /* Only show instances with non-zero next_index (active followers) */
    if (inst.next_index == 0)
      return true;

    table->field[0]->store(inst.id.c_str(), inst.id.size(),
                           system_charset_info);
    table->field[1]->store(inst.next_index);
    table->field[2]->store(inst.match_index);
    table->field[3]->store(inst.min_log_index);
    table->field[4]->store(inst.response_latency_count);
    table->field[5]->store(inst.response_latency_p50_us);
    table->field[6]->store(inst.response_latency_p99_us);
    table->field[7]->store(inst.response_latency_p999_us);
    table->field[8]->store(inst.response_latency_max_us);
    if (schema_table_store_record(thd, table) != 0)
    {
      return false;
    }
    return true;
  });

  return 0;
}

static int raft_follower_info_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_follower_info_fields;
  schema->fill_table= raft_follower_info_fill_table;
  return 0;
}

/* Status information schema. */
static struct st_mysql_information_schema raft_status_plugin=
{ MYSQL_INFORMATION_SCHEMA_INTERFACE_VERSION };

namespace Show {

ST_FIELD_INFO Raft_status_fields[]=
{
  Column("SERVER_STATUS_JSON", Longtext(65535), NOT_NULL),
  Column("PLUGIN_STATUS_JSON", Longtext(65535), NOT_NULL),
  CEnd()
};
} // namespace Show

static int raft_status_fill_table(THD *thd, TABLE_LIST *tables, COND *cond)
{
  TABLE *table= tables->table;

  // Get the latest status from the server
  raft_server_get_status();

  // Get the status as JSON string
  std::string json_status= raft_server_get_status_json();
  std::string plugin_status= raft_get_plugin_status_json();

  // Store the JSON string in the table
  table->field[0]->store(json_status.c_str(), json_status.size(), system_charset_info);
  table->field[1]->store(plugin_status.c_str(), plugin_status.size(), system_charset_info);

  if (schema_table_store_record(thd, table) != 0)
  {
    return 1;
  }

  return 0;
}

static int raft_status_init(void *p)
{
  ST_SCHEMA_TABLE *schema= (ST_SCHEMA_TABLE *)p;
  schema->fields_info= Show::Raft_status_fields;
  schema->fill_table= raft_status_fill_table;
  return 0;
}

#define RAFT_PLUGIN_MATURITY MariaDB_PLUGIN_MATURITY_STABLE
#define RAFT_PLUGIN_AUTHOR "MariaDB plc"
/* RAFT_PLUGIN_VERSION and RAFT_PLUGIN_AUTH_VERSION come from raft_version.h,
   derived from the vendored craft MARIADB_RAFT_VERSION. */

maria_declare_plugin(raft){
    MYSQL_REPLICATION_PLUGIN,      /* Type constant    */
    &raft_plugin,    /* Type descriptor  */
    "raft",                        /* Name             */
    RAFT_PLUGIN_AUTHOR,            /* Author           */
    "MariaDB Raft Plugin",         /* Description      */
    PLUGIN_LICENSE_GPL,            /* License          */
    raft_init,       /* Init function    */
    raft_deinit,     /* Deinit function  */
    RAFT_PLUGIN_VERSION,            /* Version (hex)    */
    raft_status_variables,          /* Status variables */
    raft_system_variables,          /* System variables */
    RAFT_PLUGIN_AUTH_VERSION,       /* String version   */
    RAFT_PLUGIN_MATURITY            /* Maturity         */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_latency_stats_plugin,
    "RAFT_LATENCY_STATS",                        /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft latency statistics",                   /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_latency_stats_init,                      /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_cert_failures_plugin,
    "RAFT_CERT_FAILURES",                        /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft certification failures",               /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_cert_failures_init,                      /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_cluster_connections_plugin,
    "RAFT_CLUSTER_CONNECTIONS",                  /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft cluster connections",                  /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_cluster_connections_init,                /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_timers_plugin,
    "RAFT_TIMERS",                               /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft timers",                               /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_timers_init,                             /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_rpc_sent_plugin,
    "RAFT_RPC_SENT",                             /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft messages statistics",                  /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_rpc_sent_init,                           /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_server_instances_plugin,
    "RAFT_SERVER_INSTANCES",                     /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft server instances",                     /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_server_instances_init,                   /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_follower_info_plugin,
    "RAFT_FOLLOWER_INFO",                        /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft follower replication info",            /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_follower_info_init,                      /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
},
{
  MYSQL_INFORMATION_SCHEMA_PLUGIN,
    &raft_status_plugin,
    "RAFT_STATUS",                               /* Plugin name        */
    RAFT_PLUGIN_AUTHOR,                          /* Plugin author      */
    "Raft status JSON output",                   /* Plugin description */
    PLUGIN_LICENSE_GPL,                          /* License            */
    raft_status_init,                             /* Plugin Init        */
    0,                                           /* Plugin Deinit      */
    RAFT_PLUGIN_VERSION,                         /* Version (hex)      */
    NULL,                                        /* Status variables   */
    NULL,                                        /* System variables   */
    RAFT_PLUGIN_AUTH_VERSION,                    /* Version (string)   */
    RAFT_PLUGIN_MATURITY                         /* Maturity           */
} maria_declare_plugin_end;
