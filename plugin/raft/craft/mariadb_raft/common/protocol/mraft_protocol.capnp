# Copyright (C) 2025 MariaDB plc
#
# Application meta data
#

# Generated ID, do not change
@0xdf2e217997cb3952;

# Namespace mraft for generated code
using Cxx = import "/capnp/c++.capnp";
$Cxx.namespace("mraftp");

# Microsecond resolution for timestamps
using TimePointNs = UInt64;

struct AppMeta {
  version @0 :Text; # Application version
  nodeName @1: Text; # Node name
  incomingAddress @2: Text; # Incoming address
  sstAddress @3: Text; # SST request listening address
}

struct ClusterMeta {
  # Unique cluster ID, initialized when the first node is started.
  clusterId @0 :Data;
  # Wsrep GTID domain ID
  wsrepGtidDomainId @1 :UInt32;
}

enum VoteResult {
  passed @0;   # vote is consistent with the group
  ignored @1;  # voting already happened
  canceled @2; # voting canceled
  none @3;     # voting didn't happen yet
}

# Regular certification metadata (most common case)
struct CertMeta {
  # Total order seqno associated to the write set
  seqno @0 :Int64;
  # Offset to seqno of the prior write set this depends on
  dependsOnOffset @1 :Int64;
  # Optional annotation
  annot @2 :Text;
  # Victim key path
  victimKeyPath @3 :Text;
  # Granted key path
  grantedKeyPath @4 :Text;
}

# Error voting metadata (rare case)
struct VoteResultMeta {
  # Error voting verdict
  voteResult @0 :VoteResult;
  # Winning vote id
  voteId @1 :Data;
  # Maximum seqno processed by all nodes
  commitCut @2 :Int64;
}

# Discriminated certification result. The wire format always wraps the
# certification metadata in this union, so the reader knows up front
# whether the carried payload is a regular CertMeta or a VoteResultMeta
# rather than having to infer it from the surrounding event's
# certification result code.
struct CertResult {
  union {
    cert @0 :CertMeta;
    vote @1 :VoteResultMeta;
    # Forward compatibility: unknown result types stored as raw data
    unknown @2 :Data;
  }
}

#
# Write set schema
#

struct KeySetNode {
  enum Type {
    shared @0;      # Higher level resource shared between clients, e.g. SQL table
    reference @1;   # Resource referenced but not modified, e.g. parent row
    update @2;      # Resource is modified
    exclusive @3;   # Resource is either created or deleted
  }

  path @0 :Data;
  type @1 :Type;
  # Node list is required to be ordered by path
  nodes @2 :List(KeySetNode);
}

struct WriteSet {
  # Write set operation type
  enum Kind {
    toi @0;         # Total order isolation
    trxAtomic @1;   # Atomic transaction write set
    trxStart @2;    # First fragment of SR transaction
    trxFragment @3; # SR transaction fragment
    # XA prepare is certified as a regular write set as it is
    # based on streaming replication and carries certification
    # key information
    xaPrepare @4;  # XA prepare
    trxCommit @5;   # SR Commit
    trxRollback @6; # SR Rollback
    # XA COMMIT and XA ROLLBACK are separate union members in ReadOrWriteSet
  }
  # Parallel applying policy for write set
  enum PaPolicy {
   safe @0;
   lastCommitted @1;
   unsafe @2;
  }
  kind @0 :Kind;
  paPolicy @1 :PaPolicy;
  # Origin client session identifier. This is usually set only for transactions
  clientId @2 :UInt64;
  # Origin transaction identifier or SR transaction identifier for
  # xaCommit/xaRollback
  transactionId @3 :UInt64;
  readViewLow @4 :Int64;   # Lowest read view for SSI
  # Transaction read view for SSI as an offset from readViewLow
  readViewOffset @5 :Int64;
  # Last committed at the time of write set replication as an offset from
  # readViewLow
  lastCommittedOffset @6 :Int64;
  keys @7 :KeySetNode;     # Certification key set root node
  data @8 :Data;           # Write set payload
}

struct ReadSet
{
  enum Kind {
    keepAlive @0; # For heartbeats
    syncWait @1; # For consistent read operations
  }
  kind @0 :Kind;
  lastCommitted @1 :Int64; # Last committed seqno
}

struct ErrorVote {
  data @0 :Data;      # error contents
  senderId @1 :Data;  # sender identifier
  seqno @2 :Int64;    # action seqno
  position @3 :Int64; # action position in the log
}

struct NboBeginData {
  keys @0 :KeySetNode;            # Certification key set root node
  data @1 :Data;                  # Write set payload (required by client)
}

struct NboEndData {
  beginRpcId @0 :Int64;           # RPC sequence number from NBO_BEGIN
  beginIncarnation @1 :Int64;     # Incarnation from NBO_BEGIN request
  beginClientId @2 :Data;         # Client ID from NBO_BEGIN request
  # The following fields are informative and must not be relied on
  # in client code or certifier code.
  beginSeqno @3 :Int64;           # Sequence number from NBO_BEGIN
}

struct XaData {
  # XA operation identifier
  transactionId @0 :UInt64;
  # Origin node ID for distributed XA transactions
  xaOriginNodeId @1 :Data;
  # Last committed at the time of XA operation
  lastCommitted @2 :Int64;
}

struct ReadOrWriteSet
{
  union {
    read @0 :ReadSet;
    write @1 :WriteSet;
    vote @2 :ErrorVote;
    nboBegin @3 :NboBeginData;
    nboEnd @4 :NboEndData;
    xaCommit @6 :XaData;
    xaRollback @7 :XaData;
    # Forward compatibility: unknown read/write set types stored as raw data
    unknown @5 :Data;
  }
}
