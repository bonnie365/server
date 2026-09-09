# Raft Replication Plugin

## Introduction

This directory contains an implementation of Raft Replication
Plugin (Raft). The replication system is based on Raft consensus
protocol, extended with certification functionality. The Raft
protocol is implemented by Craft library, included as a submodule.

## Supported Platforms

In MariaDB Enterprise the Raft Plugin is built and shipped by default on the
following Linux platforms:

- RHEL / Rocky / Alma / CentOS **9** and **10**
- **all** Ubuntu versions
- Debian **12** and **13**

On other platforms (for example RHEL/Rocky/Alma 8 or older, Debian 11 or older,
SLES, and non-Linux systems) the plugin is not built. This applies equally to
RPM, DEB and binary tarball (bintar) packages. See `README-developers.md` for
the build-time details and how to override the default.

## Configuration

In order to start using Raft Plugin, the following variables
must be set in the server configuration section:
```
plugin-load-add=raft
wsrep-provider=raft
```

The `wsrep_node_address` is used by default to determine the listen
address and listen port. If the port is not specified in `wsrep_node_address`
or the `wsrep_node_address` is autodetected, `raft_listen_port`
is used to determine the listen port.

System variable `wsrep_provider_options` is not effective for Raft Plugin,
nor is the `wsrep_provider` plugin for system variables. Instead, the
Raft Plugin configuration is done via System Variables listed below.

## Plugin Variables

All timeout variables use milliseconds as the unit.

### `raft_node_id`

Unique node identifier. The identifier can be either a human-readable
string up to 15 characters long or a UUID. If human-readable name
is used, it must be unique within the cluster. If another node
with the same name already exists in the cluster, the newly added
node will fail connecting the cluster.

The special value 'auto' is reserved for generating a UUID
whenever the server starts from a clean state. This is mainly useful
for test scenarios where the grastate.dat is removed,
and the node is expected to rejoin the cluster before
the previous instance is evicted from the group.

- **Default:** `auto`
- **Values:** Human-readable string (max 15 chars) or UUID

### `raft_node_weight`

Node weight for replication and voting quorum. The default
weight is 1, all nodes in the cluster have the same weight
in voting and replication.

⚠️ **PRODUCTION WARNING:** Using unequal weights in a cluster is
unsafe for production workloads. Weighted quorum does not guarantee
that data is replicated on the majority of servers before log events
are committed on the leader, which can lead to data loss scenarios.

This setting is mainly useful for testing and should not be used in
production.

- **Default:** `1`
- **Range:** `1` to `256`

### `raft_listen_port`

Port to listen for incoming cluster connections.

- **Default:** `50002`
- **Range:** `0` to `65535`

### `raft_sst_listen_port`

Port to listen for SST requests.

- **Default:** `50001`
- **Range:** `0` to `65535`

### `raft_bind_address`

The local network address the node uses for its Raft cluster
communication. The node binds its listening sockets to this address —
both the acceptor for incoming cluster connections and the one for
incoming SST connections — and uses it as the source address when
connecting out to the other nodes. On a host with several network
interfaces this confines all Raft traffic to one chosen interface, for
example a dedicated internal or replication network, instead of the
node listening on every interface.

When left empty the node listens on all local interfaces (the wildcard
address `0.0.0.0` or `::`) and lets the OS choose the source address for
outgoing connections. Host names are not accepted.

- **Default:** empty string
- **Values:** A local IPv4 or IPv6 address, without a port

### `raft_data_dir`

Data directory where to store replication logs and
other node persistent state.

- **Default:** `./`

### `raft_log_level`

Verbosity level for logging. Supported values are ERROR, WARN, INFO
and DEBUG. The DEBUG setting may get very verbose, so it should be
used sparingly (see also raft_log_filter).

- **Default:** `INFO`
- **Values:** `ERROR`, `WARN`, `INFO`, `DEBUG`

### `raft_log_filter`

In order to reduce amount of logging on DEBUG level, this filter
can be used to select output from specific operations. The
format is comma separated list of strings, e.g. 'rvc_send,rvc_recv'.
The actual useful values for filter depend on underlying
Craft implementation and is subject to change.

- **Default:** `admin,client,server,replication_service`

### `raft_flow_control_drift_limit`

Maximum index drift allowed between nodes before flow control
throttling activates. When the difference between the slowest and
fastest node commit positions exceeds this limit, the leader
begins throttling requests.

- **Default:** `100`
- **Range:** `0` to `4294967295`

### `raft_flow_control_max_throttle_rate`

Maximum request rate (requests per second) to sustain when flow
control throttling is active. Lower values provide more aggressive
throttling.

- **Default:** `100`
- **Range:** `0` to `4294967295`

### `raft_event_store_file_size`

Maximum size of single log file in bytes.

- **Default:** `134217728` (128 MB)
- **Range:** `1048576` (1 MB) to `1048576000` (1000 MB)

When a log file reaches this size, a new file is created.

### `raft_event_store_max_memory`

Maximum size of the in-memory event store buffer in bytes.

- **Default:** `33554432` (32 MB)
- **Range:** `1048576` (1 MB) to `10485760000` (10000 MB)

Events are cached in memory for faster access before being written to disk.

### `raft_event_store_max_size`

Maximum total size of the event store on disk in bytes.

- **Default:** `536870912` (512 MB)
- **Range:** `1048576` (1 MB) to `1048576000000` (1000000 MB)

Older log files are purged when this limit is exceeded.

### `raft_log_durability`

Controls the durability level of Raft log writes.

- **Default:** `FLUSH`
- **Values:**
  - `FLUSH` - Logs are flushed up to the Raft commit index before
    applying transactions.
  - `SYNC` - Provides full durability. Followers sync logs to disk
    before acknowledging requests to the leader.

### `raft_heartbeat_timeout`

Interval at which leader sends heartbeat messages. Shorter
intervals provide faster failure detection but increase network
traffic.

- **Default:** `1000`
- **Range:** `100` to `4294967295`

### `raft_election_timeout`

Time follower waits without leader messages before starting
election. Should be significantly larger than raft_heartbeat_timeout
to avoid unnecessary elections.

- **Default:** `5000`
- **Range:** `500` to `4294967295`

### `raft_vote_timeout`

Time candidate waits for a majority of granted votes during
election. Uses exponential backoff up to raft_max_vote_timeout.

- **Default:** `200`
- **Range:** `100` to `4294967295`

### `raft_max_vote_timeout`

Upper bound for raft_vote_timeout after exponential backoff. Limits
how long a candidate will wait between election attempts.

- **Default:** `1500`
- **Range:** `100` to `4294967295`

### `raft_eviction_timeout`

Timeout after which session to replication system is considered
expired if there is no activity. If the node cannot communicate
with the leader within this time period, it will be evicted from
the cluster.

- **Default:** `15000`
- **Range:** `1000` to `4294967295`

### `raft_liveness_timeout`

Timeout after which the node is considered unresponsive. If no
replication events appear in the log within this period, the
node moves to non-primary state.

- **Default:** `20000`
- **Range:** `1000` to `4294967295`

### `raft_max_reconnect_attempts`

Number of attempts to reconnect to the cluster after ending up in
disconnected state.

- **Default:** `5`
- **Range:** `1` to `4294967295`

### `raft_key_rotation_check_interval`

Interval in seconds at which the plugin checks for binary-log master-key
rotation and pushes an updated key to the Raft server. Effective only
when encrypt_binlog is enabled.

- **Default:** `60`
- **Range:** `1` to `4294967295`

### `raft_have_ssl`

Indicates whether SSL/TLS is enabled for cluster communication.
Possible values are `YES`, `NO`, `DISABLED`.
This is a read-only variable that reflects the current SSL state.

- **Default:** `YES`
- **Values:** `YES`, `NO`, `DISABLED`

### `raft_ssl_key`

Path to the SSL private key file in PEM format. This variable is
read-only and must be set at server startup.

### `raft_ssl_cert`

Path to the SSL certificate file in PEM format. This variable is
read-only and must be set at server startup.

### `raft_ssl_ca`

Path to the CA certificate file in PEM format used to verify peer
certificates. This variable is read-only and must be set at server
startup.

### `raft_ssl_capath`

Path to a directory containing CA certificate files in PEM format.
This variable is read-only and must be set at server startup.

### `raft_ssl_cipher`

OpenSSL cipher list for TLS 1.2 and below. Uses OpenSSL cipher
string format. This variable is read-only and must be set at server
startup.

### `raft_ssl_crl`

Path to the Certificate Revocation List (CRL) file.
This variable is read-only and must be set at server startup.

### `raft_ssl_crlpath`

Path to a directory containing Certificate Revocation List files.
This variable is read-only and must be set at server startup.

### `raft_tls_version`

Comma-separated list of allowed TLS protocol versions.
Supported values include `TLSv1.2` and `TLSv1.3`.
Default includes both TLSv1.2 and TLSv1.3.
This variable is read-only and must be set at server startup.

### `raft_ssl_ciphersuites`

List of permitted TLS 1.3 ciphersuites. This is separate from
`raft_ssl_cipher` which applies to earlier TLS versions.
This variable is read-only and must be set at server startup.

### `raft_ssl_verify_depth`

Maximum depth for certificate chain verification.

- **Default:** `9`
- **Range:** `0` to `4294967295`

This variable is read-only and must be set at server startup.

### `raft_ssl_verify_server_cert`

Verify server's certificate to prevent man-in-the-middle attacks

- **Default:** `NO`
- **Values:** `YES`, `NO`

### `raft_ssl_verbose`

Enable verbose logging for SSL context initialization.

- **Default:** `1`
- **Range:** `0` to `2`

0 - disable verbise logging
1 - enable verbose logging
2 - additionally enable SSL diagnostic callbacks

This variable is read-only and must be set at server startup.

### `raft_leadership_priority`

Priority for the current node to become a leader.

- **Default:** `0`
- **Range:** `-2147483647` to `2147483647`

### `raft_applied_event_memory_limit`

Maximum memory in bytes used by write set payloads of replication
events that have been received but not applied yet. When the limit
is exceeded, the plugin stops receiving events from the local Raft
server until enough events have been applied. The limit is soft: a
single write set larger than the limit is always received.

- **Default:** `134217728` (128 MB)
- **Range:** `0` to `18446744073709551615`
- **Values:** `0` disables the limit

### `raft_segment_id`

Node segment ID that identifies its datacenter. The identifier can
be either a human-readable string up to 15 characters long or a
UUID. The default value (unset) indicates no segmentation. This
variable is read-only and must be set at server startup.

- **Default:** unset (no segmentation)
- **Values:** Human-readable string (max 15 chars) or UUID

## Status Variables

### `raft_current_log_index`

Index of the last processed replication event from the
replication log.

### `raft_current_leader_term`

The current Raft term number. The value is updated when the
local node becomes aware of term changes through leader
elections or heartbeats.

### `raft_current_leader_node_id`

The node ID corresponding to current leader as reported by
local Leader Tracker. The value may be empty if the local
Leader Tracker has lost connection with the cluster, or
may be temporarily out of date if there are many rapid
leader changes.

### `raft_node_id`

The node identifier currently used by the local server.
When `raft_node_id` is set to `auto`, this exposes the
runtime-generated UUID so that it can be inspected via
`SHOW STATUS`.

### `raft_flow_control_active`

Boolean denoting whether the flow control is currently active.
The value is updated only on Leader.

### `raft_flow_control_requested`

Number of times the flow control has been requested.
The value is updated only on Leader.

### `raft_flow_control_queue_length`

Number of requests currently queued in flow control.
The value is updated only on Leader.

### `raft_flow_control_last_committed_drift`

The drift between minimum and maximum of last committed log
indices reported by the nodes. The value is updated only on
Leader.

### `raft_applied_event_bytes`

Current payload bytes of remote write sets handed to the server
which have not been reported committed yet.

### `raft_applied_event_bytes_max`

High water mark of `raft_applied_event_bytes` since server start.

### `raft_applied_event_count`

Number of write sets accounted in `raft_applied_event_bytes`.

### `raft_applied_event_memory_paused`

Non-zero while event delivery is paused because
`raft_applied_event_bytes` exceeded `raft_applied_event_memory_limit`.

### `raft_applied_event_memory_pauses`

Number of times event delivery has been paused on the
`raft_applied_event_memory_limit`.

### `raft_event_store_disk_total_bytes`

Total size in bytes of the event store on disk. Reported as `0`
when the Raft server process is not running or the status
has not yet been populated.

### `raft_event_store_disk_bytes_read`

Cumulative number of bytes read from the event store disk files
since the Raft server process started.

### `raft_event_store_disk_bytes_written`

Cumulative number of bytes written to the event store disk files
since the Raft server process started.

### `raft_event_store_memory_bytes`

Current amount of memory (in bytes) used by the in-memory
portion of the event store.

### `raft_event_store_first_index`

Log index of the oldest entry that is still retained in the
event store. The value is reset to `0` if the event store status
cannot be retrieved.

### `raft_event_store_last_index`

Log index of the most recent entry persisted in the event
store. The value is reset to `0` if the event store status cannot
be retrieved.

### `raft_event_batch_mean`

Mean (average) size of event batches processed by the Raft server.
This value represents the average number of events grouped together
in a single batch during replication. The value is computed over
rolling sample window.

### `raft_event_batch_max`

Maximum size of event batches processed by the Raft server.
This value represents the largest number of events grouped together
in a single batch during replication. The value is computed over
rolling sample window.

### `raft_segment_id`

The segment ID currently used by the local server, as set by
`raft_segment_id` system variable.

## Information Schema Tables

### `RAFT_CERT_FAILURES`

Displays meta data from limited set of write set certification
failures.

### `RAFT_CLUSTER_CONNECTIONS`

Displays connections between cluster nodes.

### `RAFT_TIMERS`

Displays active timers on the node.

### `RAFT_RPC_SENT`

Displays counts of sent RPC messages by type.

### `RAFT_LATENCY_STATS`

Displays latency statistics for various Raft operations. The table shows
percentile and maximum latency values for different operation types.

The table contains the following columns:
- `NAME` (VARCHAR): Name of the latency metric (local_write_set, apply,
  certification, log_write, log_flush, flow_control_wait)
- `P50_US` (BIGINT UNSIGNED): 50th percentile latency in microseconds
- `P99_US` (BIGINT UNSIGNED): 99th percentile latency in microseconds
- `P999_US` (BIGINT UNSIGNED): 99.9th percentile latency in microseconds
- `MAX_US` (BIGINT UNSIGNED): Maximum latency in microseconds

The names of the latency metrics reflect internal implementation and
are subject to change.

### `RAFT_SERVER_INSTANCES`

Displays basic information about all servers in the Raft cluster, including
both active and inactive nodes.

The table contains the following columns:
- `ID` (VARCHAR): Server identifier
- `ADDRESS` (VARCHAR): Network address of the server
- `LEADERSHIP_PRIORITY` (BIGINT): Priority for becoming leader

### `RAFT_FOLLOWER_INFO`

Displays detailed replication information for active followers only.
A follower is considered active if its next_index is non-zero.

The table contains the following columns:
- `ID` (VARCHAR): Server identifier
- `NEXT_INDEX` (BIGINT): Next log index to send to this follower
- `MATCH_INDEX` (BIGINT): Highest log index known to be replicated on this follower
- `MIN_LOG_INDEX` (BIGINT): Minimum log index retained by this follower
- `RESPONSE_LATENCY_COUNT` (BIGINT UNSIGNED): Number of response latency samples
- `RESPONSE_LATENCY_P50_US` (BIGINT UNSIGNED): 50th percentile response latency in microseconds
- `RESPONSE_LATENCY_P99_US` (BIGINT UNSIGNED): 99th percentile response latency in microseconds
- `RESPONSE_LATENCY_P999_US` (BIGINT UNSIGNED): 99.9th percentile response latency in microseconds
- `RESPONSE_LATENCY_MAX_US` (BIGINT UNSIGNED): Maximum response latency in microseconds

### `RAFT_STATUS`

Displays the complete server status as a JSON document. This table provides
a comprehensive view of the Raft server's internal state, including all
metrics, connections, timers, and statistics in their raw JSON format.

This table is useful for providing a complete snapshot of the Raft server's
internal state for debugging and monitoring purposes.

The table contains a single row with the following columns:

- `SERVER_STATUS_JSON` (LONGTEXT): Complete JSON document containing the
  Raft server status.
- `PLUGIN_STATUS_JSON` (LONGTEXT): JSON document containing plugin-level
  status.

Note: The JSON structure may be extended in future versions to include
additional server and plugin-level status information.

## Limitations

### Partially Functional Features

#### Allowlist

Allowlist filtering currently affects only connections accepted
by Raft Plugin, that is incoming SST requests. Raft server
does not implement allowlist filtering at the moment.

### Features not Supported

The following features are present in ES-Galera, but have not
yet been implemented in Raft Plugin.

- Performance schema table `galera_group_members`
