/* Copyright 2022 Codership Oy <info@codership.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301  USA */

#ifndef PLUGIN_RAFT_REPLICATION_H
#define PLUGIN_RAFT_REPLICATION_H

#include <mysql/plugin.h>
#include <my_compiler.h>

#ifdef __cplusplus
extern "C"
{
#endif

  /*************************************************************************
    API for Raft replication plugin (MYSQL_REPLICATION_PLUGIN).
  */

#define MYSQL_RAFT_REPLICATION_INTERFACE_VERSION 0x0203

/*
  Helper macros and type definitions.
 */
#define RRP_WARN_UNUSED_RESULT __attribute__((warn_unused_result))

  /** PSI socket key type. This must match the type used in
    mysql/psi/psi.h */
  typedef unsigned int PSI_socket_key;

  /** Client session identifier. */
  typedef unsigned long long rrp_client_id_t;

  /** Transaction identifier. */
  typedef unsigned long long rrp_trx_id_t;

  /** Total order sequence number. */
  typedef long long rrp_seqno_t;

  /** Identifier data type. */
  typedef struct st_rrp_id
  {
    /** Binary identifier data buffer. */
    char data[16];
    /** Actual size of the identifier data in bytes. */
    size_t size;
  } MY_ALIGNED(8) rrp_id_t;

  typedef enum
  {
    /** In replication group, using primary view to keep it consistent
        with original terminology. */
    RRP_VIEW_PRIMARY,
    /** Replication group uncreachable (e.g. non-primary). */
    RRP_VIEW_NON_PRIMARY,
    /** Disconnected from replication group. */
    RRP_VIEW_DISCONNECTED
  } rrp_view_type_t;

/** Maximum length of logical member name in rrp_member_t.
    The length is sufficient to accommodate typical hostnames. */
#define RRP_MEMBER_NAME_LEN 256
/** Maximum length of incoming address in rrp_member_t. */
#define RRP_INCOMING_ADDRESS_LEN 256
  typedef struct st_rrp_member
  {
    /** Unique identifier of the member. */
    rrp_id_t id;
    /** Optional unique human readable name. */
    char name[RRP_MEMBER_NAME_LEN];
    /** Optional incoming address. */
    char incoming_address[RRP_INCOMING_ADDRESS_LEN];
  } rrp_member_t;

  /** Container for members. */
  typedef struct st_rrp_members
  {
    const rrp_member_t *members;
    size_t size;
  } rrp_members_t;

  /** Structure representing cluster configuration view event */
  typedef struct st_rrp_view
  {
    /** View type */
    rrp_view_type_t type;
    /** View identifier, representing cluster identifier */
    rrp_id_t view_id;
    /** Sequence number corresponding to view event */
    rrp_seqno_t seqno;
    /** Members in the view */
    rrp_members_t members;
    /** The index of the entry in the members list representing
     *  this node. If the node is not part of the view, set to -1. */
    ssize_t own_index;
    /** Internal position of the plugin, exposed so that it can
     *  be persisted for crash recovery. */
    int64_t provider_position;
  } rrp_view_t;

  /** Helper struct for passing immutable data over the API */
  typedef struct st_rrp_const_buf
  {
    /** Pointer to data buffer */
    const void *data;
    /** Size of the memory region pointed by the data pointer */
    size_t size;
  } rrp_const_buf_t;

  /*
    Interface definitions.
   */

  /** Certification result. */
  typedef enum
  {
    /** Certification was success, total order sequence number assigned. */
    RRP_CERT_SUCCESS,
    /** Certification failed because of key conflict. */
    RRP_CERT_CONFLICT,
    /** Write set was rejected for other reason. */
    RRP_CERT_REJECT,
    /** The request will be logged without certification. */
    RRP_CERT_SKIP,
    /** The request is canceled (possibly due to the shutdown). */
    RRP_CERT_CANCEL,
    /** The request was not certified. */
    RRP_CERT_NONE,
  } rrp_cert_result_t;

  /** Certification meta information. */
  typedef struct st_rrp_cert_meta
  {
    /** The cluster id */
    rrp_id_t cluster_id;
    /** Originating member ID. */
    rrp_id_t id;
    /** Sequence number assigned in case of successful certification. */
    rrp_seqno_t seqno;
    /** Sequence number this write set depends on. */
    int64_t depends_on;
    /** Replication position of the provider (log index). */
    int64_t provider_position;
  } rrp_cert_meta_t;

  /** Key set node representation. */
  typedef struct st_rrp_key_set_node
  {
    /** Path of the key. */
    rrp_const_buf_t path;
    /** Type of the key node. */
    int16_t type;
    /** Array of child key nodes ordered by their paths. */
    struct st_rrp_key_set_node *nodes;
    /** Number of elements in the nodes array. */
    int64_t nodes_size;
  } rrp_key_set_node_t;

  /** Write set kind enumeration. */
  typedef enum
  {
    /** Total order operation. */
    RRP_KIND_TOI,
    /** NBO operation begin. */
    RRP_KIND_NBO_BEGIN,
    /** NBO operation end. */
    RRP_KIND_NBO_END,
    /** Single write set. */
    RRP_KIND_TRX_ATOMIC,
    /** SR-transaction initial fragment. */
    RRP_KIND_TRX_START,
    /** SR-transaction follow-up fragment. */
    RRP_KIND_TRX_FRAGMENT,
    /** SR-transaction commit. */
    RRP_KIND_TRX_COMMIT,
    /** SR-transaction rollback. */
    RRP_KIND_TRX_ROLLBACK,
    /** XA-transaction prepare. */
    RRP_KIND_XA_PREPARE,
    /** XA COMMIT */
    RRP_KIND_XA_COMMIT,
    /** XA ROLLBACK */
    RRP_KIND_XA_ROLLBACK,
    /** Not assigned. */
    RRP_KIND_NONE= 255,
  } rrp_ws_kind_t;

  /** Write set parallel applying policy. */
  typedef enum st_rrp_pa_policy
  {
    /** Write set is safe to apply in parallel. */
    RRP_PA_SAFE,
    /** Write set is safe to apply in parallel, but must not start
     *  applying before transaction with seqno last_committed has
     *  committed. */
    RRP_PA_LAST_COMMITTED,
    /** Parallel applying is unsafe. */
    RRP_PA_UNSAFE
  } rrp_ws_pa_policy_t;

  /** Write set descriptor. */
  typedef struct st_rrp_write_set
  {
    /********** Input parameters **********/
    /** Client session identifier */
    rrp_client_id_t client_id;
    /** Transaction identifier */
    rrp_trx_id_t transaction_id;
    /** XA transaction node ID for XA COMMIT, XA ROLLBACK. Not set
     * for other kinds. */
    rrp_id_t xa_node_id;
    /** Read view. */
    rrp_seqno_t read_view;
    /** Last committed at the beginning of certification. */
    rrp_seqno_t last_committed;
    /** Write set kind. */
    rrp_ws_kind_t kind;
    /** Parallel applying policy. */
    rrp_ws_pa_policy_t pa_policy;
    /** Key set root. */
    rrp_key_set_node_t keys;
    /** Buffer containing write set data. */
    rrp_const_buf_t data;
    /** NBO BEGIN reference for NBO_END write sets.
     * Seqno of the corresponding NBO_BEGIN certification result. */
    int64_t nbo_begin_seqno;

    /********** Output parameters *********/
    /** Certification result assigned by the Raft plugin. */
    rrp_cert_result_t cert_result;
    /** Meta information valid only upon successful certification. */
    rrp_cert_meta_t cert_meta;
  } rrp_write_set_t;

  /* Error voting result. */
  typedef enum
  {
    /** Apply error is consistent with other members. */
    RRP_VOTE_PASSED,
    /** Apply error is inconsistent with other memebers. */
    RRP_VOTE_REJECTED,
    /** The request is canceled (possibly due to the shutdown). */
    RRP_VOTE_CANCELED,
    /** The voting has not completed. */
    RRP_VOTE_NONE,
  } rrp_vote_result_t;

  typedef struct st_rrp_apply_error
  {
    /********** Input parameters **********/
    /** Byte array that contains error description. Empty for no error */
    rrp_const_buf_t data;
    /** Client identifier */
    rrp_id_t sender_id;
    /** Seqno assigned to the event that failed to apply. */
    rrp_seqno_t seqno;
    /** Log position of the event that failed to apply. */
    int64_t position;
  } rrp_apply_error_t;

  /* Type tag for server side command handler context. */
  typedef struct st_rrp_command_handler_context rrp_command_handler_context_t;
  /** Command handler. Passed to various calls which require custom handling.
   */
  typedef struct st_rrp_command_handler
  {
    /** Handle the command on plugin side.
     *
     * @param ctx Context which was provided by the caller.
     * @param error_code Error code for operation, zero means success.
     * @param ptr Command specific data set by the plugin.
     */
    void (*handle)(rrp_command_handler_context_t *ctx, int error_code,
                   const void *ptr);
    /** Context pointer passed to the handle function. */
    rrp_command_handler_context_t *ctx;
  } rrp_command_handler_t;

  /** Log message levels. */
  typedef enum enum_rrp_log_level
  {
    RRP_LOG_ERROR,
    RRP_LOG_WARN,
    RRP_LOG_INFO,
    RRP_LOG_DEBUG,
    RRP_LOG_LEVEL_MAX= RRP_LOG_DEBUG
  } rrp_log_level_t;

  /** Enumeration for node isolation mode. */
  typedef enum enum_rrp_node_isolation
  {
    /** Can communicate with cluster */
    RRP_NODE_ISOLATION_NONE,
    /** Keep service running but close connections. */
    RRP_NODE_ISOLATION_CONNECTIVITY,
    /** Force disconnect without graceful leave. */
    RRP_NODE_ISOLATION_DISCONNECTED
  } rrp_node_isolation_t;

  /* Enumeration for allowlist key type. */
  typedef enum enum_rrp_allowlist_key
  {
    /* IP check. */
    RRP_ALLOWLIST_IP,
    /* SSL check. */
    RRP_ALLOWLIST_SSL
  } rrp_allowlist_key_t;

  /** Type tag for server side handler context. */
  typedef struct st_rrp_handler_context rrp_handler_context_t;

  /** Type tag for connection monitor key. */
  typedef const void* rrp_connection_key_t;

  /** Callbacks for handling raft replication events. */
  typedef struct st_rrp_handler
  {
    /** Called when successfully connected to the cluster.
     * @param ctx Handler context
     * @param view Initial view after connection
     * @return 0 on success, non-zero on error
     */
    int (*handle_connected)(rrp_handler_context_t *,
                            const rrp_view_t *) RRP_WARN_UNUSED_RESULT;
    /** Called when cluster view changes.
     * @param ctx Handler context
     * @param view New cluster view
     * @return 0 on success, non-zero on error
     */
    int (*handle_view)(rrp_handler_context_t *,
                       const rrp_view_t *) RRP_WARN_UNUSED_RESULT;
    /** Called when a write set needs to be applied.
     * @param ctx Handler context
     * @param write_set Write set to apply
     * @param local True if write set originated from this node
     * @return 0 on success, non-zero on error
     */
    int (*handle_write_set)(rrp_handler_context_t *, rrp_write_set_t *,
                            bool) RRP_WARN_UNUSED_RESULT;
    /** Called when an error vote needs to be handled.
     * @return 0 on success, non-zero on error
     */
    int (*handle_error_vote)(rrp_handler_context_t *, rrp_apply_error_t *,
                             rrp_vote_result_t, bool) RRP_WARN_UNUSED_RESULT;
    /** Called to synchronize with the cluster.
     * @param ctx Handler context
     * @return 0 on success, non-zero on error
     */
    int (*handle_sync)(rrp_handler_context_t *) RRP_WARN_UNUSED_RESULT;
    /** Called when SST (State Snapshot Transfer) is requested.
     * @param ctx Handler context
     * @param method SST method to use
     * @param receive_address Address where SST should be sent
     * @return 0 on success, non-zero on error
     */
    int (*handle_sst_request)(rrp_handler_context_t *, const char *method,
                              const char *receive_address)
        RRP_WARN_UNUSED_RESULT;
    /** Get the last committed sequence number.
     * @param ctx Handler context
     * @return Last committed sequence number
     */
    rrp_seqno_t (*get_last_committed)(const rrp_handler_context_t *);
    /** Called on a new connection attempt to check if the connection
     * is allowed.
     * @return True if connection is allowed, false otherwise
     **/
    bool (*allowlist_check)(rrp_handler_context_t *, rrp_allowlist_key_t,
                            rrp_const_buf_t) RRP_WARN_UNUSED_RESULT;
    /** Called when a new connection is connected
     * @param ctx         Handler context
     * @param id          Connection key
     * @param scheme      Connection scheme
     * @param local_addr  Local address
     * @param remote_addr Remote address
     */
    void (*notify_connected)(rrp_handler_context_t *, rrp_connection_key_t id,
                             rrp_const_buf_t scheme,
                             rrp_const_buf_t local_addr,
                             rrp_const_buf_t remote_addr);
    /** Called when an existing connection is disconnected
     * @param ctx         Handler context
     * @param id          Connection key
     */
    void (*notify_disconnected)(rrp_handler_context_t *, rrp_connection_key_t id);

    /** Called when a new SSL connection is connected
     * @param ctx         Handler context
     * @param id          Connection key
     * @param cipher      SSL cipher name
     * @param subject     SSL subject name
     * @param issuer      SSL issuer name
     * @param version     SSL/TLS version
     */
    void (*notify_SSL_info)(rrp_handler_context_t *, rrp_connection_key_t id,
                            rrp_const_buf_t cipher,
                            rrp_const_buf_t subject,
                            rrp_const_buf_t issuer,
                            rrp_const_buf_t version);

    /** Called after notify_SSL_info with the TLS details that the wsrep
     * connection monitor service has no field for.
     * @param ctx         Handler context
     * @param id          Connection key
     * @param tls_mode    Mode in force: "disabled", "encrypt" or "verify_ca"
     * @param verify      Peer certificate verification result: "OK" or the
     *                    X509 error. Empty if the mode does not verify.
     * @param not_before  Start of the peer certificate validity period
     * @param not_after   End of the peer certificate validity period.
     *                    Empty, with not_before, if the peer sent no
     *                    certificate.
     */
    void (*notify_TLS_details)(rrp_handler_context_t *,
                               rrp_connection_key_t id,
                               rrp_const_buf_t tls_mode,
                               rrp_const_buf_t verify,
                               rrp_const_buf_t not_before,
                               rrp_const_buf_t not_after);
    /** Log a message with specified level.
     * @param level Log level
     * @param msg Message to log
     */
    void (*log_message)(rrp_log_level_t, const char *msg);

    /**
     * Get PSI_socket_key for plugin connections
     */
    PSI_socket_key (*get_psi_socket_key)();

    /**
     * Called when the persistent inconsistent state of the node changes,
     * and once when the plugin is initialized if the node was left
     * inconsistent by a previous run. The node becomes inconsistent when it
     * loses an error vote; this is recorded in the state file (like zeroing
     * the state UUID in Galera) and lasts until the node has been brought
     * back in sync with the cluster, i.e. has successfully joined after an
     * SST. May be called with plugin mutexes held, must not block.
     * @param ctx Handler context
     * @param inconsistent True if the node is inconsistent
     */
    void (*handle_inconsistency)(rrp_handler_context_t *, bool inconsistent);
    /** Server side context passed to callback functions. */
    rrp_handler_context_t *context;
  } rrp_handler_t;

  /** Cluster-wide configuration options.
   * Configuration options which are set on bootstrap node
   * and need to be consistently set in the cluster will be set
   * here. */
  typedef struct st_rrp_cluster_config
  {
    /** Wsrep GTID Domain ID. The domain ID from bootstrap
     * node will be the effective one. */
    uint wsrep_gtid_domain_id;
  } rrp_cluster_config_t;

  typedef struct st_rrp_connect_args
  {
    /** Name of the cluster. */
    const char *cluster_name;
    /** Human readable name of the node. */
    const char *node_name;
    /** Cluster address. */
    const char *cluster_address;
    /** Node incoming address. */
    const char *incoming_address;
    /** Cluster config  */
    rrp_cluster_config_t cluster_config;
    /** Start position. */
    int64_t start_position;
    /** Bootstrap option. */
    bool bootstrap;
    /** Bootstrap seqno from binlog GTID state. */
    int64_t bootstrap_seqno;
  } rrp_connect_args_t;
  /*
    Raft replication plugin descriptor.

    Implements a custom provider functionality for WSREP.
  */
  struct st_mysql_raft_replication
  {
    /** Plugin interface version number. */
    int interface_version;

    /** Initialize replication plugin with node address and handlers.
     * @param node_address Address of this node
     * @param handler Event handlers for replication events
     * @return 0 on success, non-zero on error
     */
    int (*init)(const char *node_address, rrp_handler_t *handler);
    /** Deinitialize replication plugin and cleanup resources. */
    void (*deinit)();
    /** Run replication service event loop.
     * @return 0 on success, non-zero on error
     */
    int (*run)();
    /** Connect to cluster with specified parameters.
     * @param args Connection arguments including cluster address, node name, etc.
     * @return 0 on success, non-zero on error
     */
    int (*connect)(const rrp_connect_args_t *args);
    /** Disconnect from cluster gracefully.
     * @return 0 on success, non-zero on error
     */
    int (*disconnect)();
    /** Perform a synchronous operation in the cluster. The command handler
        will be called when it can be guaranteed that all causally preceding
        operations have been applied by the plugin.
     * @param handler Command handler to call when sync is complete
     * @return 0 on success, non-zero on error
     */
    int (*sync_wait)(rrp_command_handler_t handler);
    /** Report error on applying the action. */
    int (*error_on_apply)(rrp_apply_error_t*);
    /** Certify a write set. The certification result will be delivered
        via handle_write_set() callback. The caller must ensure that the
        @p write_set remains valid until the handle_write_set() has been
        called. Return zero on success, non-zero system error code on
        failure. In case of error, the write_set can be freed.
     * @param write_set Write set to certify
     * @param is_bf_aborted_fn Function to check if transaction has been BF
     *        aborted
     * @param ctx Context to pass to the is_bf_aborted_fn
     * @return 0 on success, non-zero on error
     */
    int (*certify)(rrp_write_set_t *write_set,
                   bool (*is_bf_aborted_fn)(void *), void *ctx);
    /** Release event on plugin side after it has been fully committed.
     * @param position Provider position to release
     */
    void (*release_committed)(int64_t position);
    /** Desync node from the cluster flow control.
     * @param handler Command handler to call when desync is complete
     * @return 0 on success, non-zero on error
     */
    int (*desync)(rrp_command_handler_t handler);
    /** Resync node back to cluster flow control.
     * @param handler Command handler to call when resync is complete
     * @return 0 on success, non-zero on error
     */
    int (*resync)(rrp_command_handler_t handler);
    /** Send a request to pause the provider.
     * @param handler Command handler to call when pause is complete
     * @return 0 on success, non-zero on error
     */
    int (*pause)(rrp_command_handler_t handler);
    /** Send a request to resume the provider.
     * @param handler Command handler to call when resume is complete
     * @return 0 on success, non-zero on error
     */
    int (*resume)(rrp_command_handler_t handler);
    /** Report SST donation completion.
     * @param seqno Sequence number of the donated state
     * @param err Error code, 0 for success
     * @return 0 on success, non-zero on error
     */
    int (*sst_sent)(rrp_seqno_t seqno, int err);
    /** Set isolation mode for the node.
     * @param isolation Isolation mode to set
     * @return 0 on success, non-zero on error
     */
    int (*set_node_isolation)(rrp_node_isolation_t isolation);
    /** Re-read the configured TLS material and put it in force for
     * connections started from now on. Established connections keep
     * the material they were built with.
     * @return 0 on success, non-zero on error
     */
    int (*reload_ssl)(void);
  };

#ifdef __cplusplus
}
#endif

#endif /* PLUGIN_RAFT_REPLICATION_H */
