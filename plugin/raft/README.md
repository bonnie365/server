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

### `raft_tls_mode`

Protection of raft cluster connections. This variable sets the TLS
posture.

- **Default:** `VERIFY_CA`
- **Values:** `DISABLED`, `ENCRYPT`, `VERIFY_CA`

| Value       | Meaning |
|-------------|---------|
| `DISABLED`  | No TLS. Connections are plaintext. |
| `ENCRYPT`   | TLS without peer authentication. Any peer is accepted, so an active man-in-the-middle is not excluded. |
| `VERIFY_CA` | TLS. Both ends validate the peer certificate against `raft_ssl_ca` or `raft_ssl_capath`. |

`VERIFY_CA` needs this configuration. Without it, the node does not start:

- A CA: `raft_ssl_ca` or `raft_ssl_capath`. Without a CA, the system
  certificate store is used, and any publicly signed certificate passes.
- A certificate and key for this node: `raft_ssl_cert` and `raft_ssl_key`,
  or one of them alone if that file holds both. Each node accepts and
  initiates connections, and the peer requires a certificate on both.

Under `VERIFY_CA`, the node also validates its own certificates as a peer
would. It does this at startup and at `FLUSH SSL`. See
[TLS configuration checks](#tls-configuration-checks).

The default `VERIFY_CA` means that a node with no TLS configuration does
not start.

A configured certificate does not change the mode. It changes only what
the node presents.

The node logs the mode at startup. It logs a warning when the mode does not
authenticate the peer (`DISABLED` or `ENCRYPT`).

The same mode applies to the connections of the plugin, of the raft server
process and of the state transfer client.

To set up a CA for one cluster, see [README-cluster-ca.md](README-cluster-ca.md).

This variable is read-only and must be set at server startup.

### `raft_ssl_key`

Path to the SSL private key file in PEM format. This variable is
read-only and must be set at server startup.

The key must not have a passphrase. One file can hold the key and the
certificate. Then this option alone is a complete configuration.

The node does not start if all accounts can write the key file. It logs a
warning if the group or other accounts have any access to it. This applies
to each file that holds a private key.

### `raft_ssl_cert`

Path to the SSL certificate file in PEM format. This variable is
read-only and must be set at server startup.

The file can hold intermediate CA certificates after the node certificate.
If the file also holds the key, this option alone is a complete
configuration.

The node presents this certificate on the connections it accepts. It also
presents it on the connections it initiates, unless
`raft_ssl_client_cert` or `raft_ssl_client_key` is set. Under `VERIFY_CA`,
a certificate with an extended key usage must then include `serverAuth`
and `clientAuth`.

If neither this nor `raft_ssl_key` is set, the node generates a
self-signed certificate at startup for the connections it accepts. No CA
signs it, so only `ENCRYPT` can use it.

### `raft_ssl_client_cert`

Path to the certificate file in PEM format that the node presents on the
connections it initiates. The file can hold intermediate CA certificates
after the certificate. If the file also holds the key, this option alone
is a complete configuration.

Use it when the CA issues a certificate for one TLS role only. Then
`raft_ssl_cert` holds a `serverAuth` certificate and this option holds a
`clientAuth` certificate.

- **Default:** unset (`raft_ssl_cert` and `raft_ssl_key` are used)

This variable is read-only and must be set at server startup.

### `raft_ssl_client_key`

Path to the private key file in PEM format for `raft_ssl_client_cert`.
The same rules apply as for `raft_ssl_key`.

This variable is read-only and must be set at server startup.

### `raft_ssl_ca`

Path to the CA certificate file in PEM format used to verify peer
certificates. This variable is read-only and must be set at server
startup.

### `raft_ssl_capath`

Path to a directory containing CA certificate files in PEM format.
This variable is read-only and must be set at server startup.

The TLS library does not read the directory. It opens a CA by its hashed
name, `<8 hex digits>.<n>`. Run `openssl rehash` on the directory to make
these names. A directory with the certificates under other names gives no
CA.

### `raft_ssl_cipher`

OpenSSL cipher list for TLS 1.2 and below. Uses OpenSSL cipher
string format. This variable is read-only and must be set at server
startup.

When unset, only forward-secret AEAD suites are used: ECDHE or DHE key
exchange with AES-GCM or ChaCha20-Poly1305. The node does not start if the
list selects no cipher that the TLS library supports.

### `raft_ssl_crl`

Path to the Certificate Revocation List (CRL) file.
This variable is read-only and must be set at server startup.

When `raft_ssl_crl` or `raft_ssl_crlpath` is set, revocation is checked for
each certificate in the peer chain, not only for the peer certificate.
Thus each CA in the chain must have a current list. A CA without a list, or
with an expired list, causes validation to fail. If nothing is revoked,
configure an empty list. Issue a new list before the `Next Update` time of
the current one.

The file can hold the lists of more than one CA.

The lists are read when a TLS context is built. To put a changed list in
force, use `FLUSH SSL`. See [Reloading TLS material](#reloading-tls-material).

A server built with wolfSSL does not support revocation lists. There, the
node does not start when `raft_ssl_crl` or `raft_ssl_crlpath` is set.

### `raft_ssl_crlpath`

Path to a directory containing Certificate Revocation List files.
This variable is read-only and must be set at server startup.

The same rules apply as for `raft_ssl_crl`. The TLS library opens a list by
its hashed name, `<8 hex digits>.r<n>`. Run `openssl rehash` on the
directory to make these names.

### `raft_tls_version`

Comma-separated list of allowed TLS protocol versions.
Supported values include `TLSv1.2` and `TLSv1.3`.
Default includes both TLSv1.2 and TLSv1.3.
This variable is read-only and must be set at server startup.

TLS 1.2 is the lowest version negotiated. If the list names `TLSv1.0` or
`TLSv1.1` with a later version, the node logs a warning and offers only the
later versions. If the list names only `TLSv1.0` or `TLSv1.1`, the node does
not start.

Renegotiation and TLS compression are always disabled.

### `raft_ssl_ciphersuites`

List of permitted TLS 1.3 ciphersuites. This is separate from
`raft_ssl_cipher` which applies to earlier TLS versions.
This variable is read-only and must be set at server startup.

- **Default:** unset
  (`TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256`)

The node does not start if the list selects no suite that the TLS library
supports.

### `raft_ssl_verify_depth`

Maximum depth for certificate chain verification.

- **Default:** `9`
- **Range:** `0` to `4294967295`

This variable is read-only and must be set at server startup.

### `raft_ssl_verbose`

Enable verbose logging for SSL context initialization.

- **Default:** `0`
- **Range:** `0` to `2`

0 - disable verbose logging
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

## TLS configuration checks

The node checks the TLS configuration at startup. If a check fails, the
node does not start, and the log names the option and the path.

Under every mode, each path option can hold only the characters `A-Z`,
`a-z`, `0-9`, `-`, `_`, `.` and `/`. `raft_ssl_cipher` and
`raft_ssl_ciphersuites` can also hold `:`, `+`, `!`, `@`, `=` and `,`. The
values go to the raft server process and to the state transfer command,
and neither can quote a value.

Under `ENCRYPT` and `VERIFY_CA`, the node also checks that:

- Each configured certificate and key file can be read and holds a
  certificate or a key. Each key goes with its certificate.
- The CA and revocation material can be loaded.
- `raft_tls_version`, `raft_ssl_cipher` and `raft_ssl_ciphersuites` select
  something that the TLS library supports.
- The key files are protected, see `raft_ssl_key`.

Under `VERIFY_CA`, the node also validates its own certificates as a peer
does: the `raft_ssl_cert` certificate for the connections it accepts, and
the `raft_ssl_client_cert` certificate (or `raft_ssl_cert`) for the
connections it initiates. A peer refuses a certificate that fails this
check, so the node refuses it first. The check finds, for example:

- A certificate that has expired, or that is not valid yet. Also check the
  system clock.
- A certificate that the configured CA does not sign. This includes a
  `raft_ssl_capath` directory without hashed names.
- A CA without a current revocation list, when revocation lists are
  configured.
- A revoked certificate.
- An extended key usage without `serverAuth` for accepted connections, or
  without `clientAuth` for initiated connections. A server built with
  wolfSSL does not do this check.

The raft server process and the state transfer client do the certificate,
key, CA and revocation checks too.

The message gives the reason from the TLS library, for example:

```
[ERROR] RAFT: This node's own certificate for connections it initiates,
ssl_client_cert '/etc/mysql/raft/node1-client.crt', does not pass the
validation this node applies to a peer: unable to get local issuer
certificate (code 20). ...
```

The same checks run at `FLUSH SSL`.

## Reloading TLS material

The node reads the certificate, key, CA and revocation files when it builds
a TLS context. `FLUSH SSL` reads them again and puts them in force:

```sql
FLUSH SSL;
```

The statement reloads the material of the plugin and of the raft server
process. It applies to the connections that start after it. Established
connections keep their material. Thus a revocation or a new certificate
takes effect when the cluster connections are made again.

The statement applies only on the node where it runs. Run it on each node
whose files changed.

The paths, `raft_tls_mode`, and the version and cipher settings do not
change. They are read-only and need a restart.

If the new material fails the checks in
[TLS configuration checks](#tls-configuration-checks), the statement fails
with `Failed to refresh WSREP SSL`. The node keeps the material that is in
force. The log gives the reason.

On a node that is not ready, for example a node without quorum, the
statement fails with `WSREP has not yet prepared node for application use`.
Set `wsrep_dirty_reads=ON` in the session to run it there.

Under `DISABLED`, the statement does nothing for the cluster connections
and does not fail.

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

### `WSREP_CONNECTIONS`

Shows one row for each cluster connection that the node initiates, and the
TLS in force on a TLS connection. Galera uses the same table. Galera fills
the first eight columns only.

| Column | Description |
| --- | --- |
| `connection_id` | Connection identifier |
| `connection_scheme` | `tcp`, `unix` or `ssl` |
| `local_address` | Local endpoint |
| `remote_address` | Remote endpoint |
| `cipher` | Negotiated cipher suite |
| `certificate_subject` | Subject of the peer certificate |
| `certificate_issuer` | Issuer of the peer certificate |
| `certificate_version` | Negotiated TLS protocol version, for example `TLSv1.3` |
| `tls_mode` | Mode in force on the connection: `disabled`, `encrypt` or `verify_ca`. Raft only |
| `certificate_verification` | `OK`, or the X509 error that rejected the peer. Empty under `encrypt`, which does not verify the peer. Raft only |
| `certificate_not_before` | Start of the validity period of the peer certificate. Raft only |
| `certificate_not_after` | End of the validity period of the peer certificate. Raft only |

The node reads `tls_mode` from the connection, not from `raft_tls_mode`.

`certificate_subject` and `certificate_issuer` are cut at 256 characters.

A connection under `raft_tls_mode=VERIFY_CA`:

```
MariaDB> SELECT * FROM INFORMATION_SCHEMA.WSREP_CONNECTIONS
    -> WHERE remote_address = '127.0.0.1:19005'\G
*************************** 1. row ***************************
           connection_id: 122073442572400
       connection_scheme: ssl
           local_address: 127.0.0.1:60371
          remote_address: 127.0.0.1:19005
                  cipher: TLS_AES_256_GCM_SHA384
     certificate_subject: /O=Example/CN=node2
      certificate_issuer: /O=Example/CN=Raft cluster1 CA
     certificate_version: TLSv1.3
                tls_mode: verify_ca
certificate_verification: OK
  certificate_not_before: Sep 23 12:57:54 2026 GMT
   certificate_not_after: Dec 26 12:57:54 2028 GMT
```

Each node also has two `unix` connections to its local raft server
process. They do not use TLS, so the columns from `cipher` on are empty.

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
