# A macro to wait for all Raft connections to be established.
# This macro should be called before inspecting Raft connections
# or segment routing information.
#
# Parameters:
#   $raft_cluster_size - Number of nodes in the Raft cluster.
#
# Preconditions:
#   Connections node_1, node_2, ..., node_$raft_cluster_size must
#   already be established by the caller.
#
# Connection mesh
# ---------------
# Each node hosts a Raft plugin and a Raft server, and rows in
# INFORMATION_SCHEMA.RAFT_CLUSTER_CONNECTIONS come from both:
#   SCOPE='plugin' - connections opened by the local plugin
#                    (Raft_io_service_status_observer in
#                    plugin/raft/raft_service.cc).
#   SCOPE='server' - connections held by the local Raft server
#                    (reported via its status JSON in
#                    plugin/raft/raft_server_manager.cc).
#
# Per node, with N = $raft_cluster_size, the following connections
# are visible on that node:
#
#   Plugin scope (originated by this node's plugin):
#     - 2 RPC connections to the local server
#     - 1 log observer connection to the local server
#     - 1 connection to each remote Raft server  (N - 1)
#     Subtotal: N + 2
#
#   Server scope (held by this node's server):
#     - 2 RPC connections from the local plugin
#     - 1 log observer connection from the local plugin
#     - 1 connection from each remote plugin     (N - 1)
#     - 1 connection to/from each remote server  (N - 1)
#     Subtotal: 2 * N + 1
#
#   Total per node: (N + 2) + (2 * N + 1) = 3 * N + 3
#
# Examples:
#     N = 3   ->   12 connections per node
#     N = 6   ->   21 connections per node
#

--let $_raft_node= $raft_cluster_size
--let $_raft_expected_connections= `SELECT 3 * $raft_cluster_size + 3`

while ($_raft_node)
{
  --connection node_$_raft_node
  --let $wait_condition = SELECT COUNT(*) = $_raft_expected_connections FROM INFORMATION_SCHEMA.RAFT_CLUSTER_CONNECTIONS
  --let $wait_condition_on_error_output = SELECT JSON_PRETTY(SERVER_STATUS_JSON) FROM INFORMATION_SCHEMA.RAFT_STATUS
  --source include/wait_condition_with_debug.inc

  --dec $_raft_node
}
