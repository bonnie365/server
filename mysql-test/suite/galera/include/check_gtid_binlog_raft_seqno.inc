# Check gtid_binlog_pos seqno is equal to Raft seqno

--let $is_raft_provider = `SELECT IF((SELECT VARIABLE_VALUE FROM information_schema.global_status WHERE VARIABLE_NAME = 'wsrep_provider_name') = 'raft', 1, 0)`

if ($is_raft_provider)
{
  --let $gtid_binlog_seqno = `SELECT CAST(SUBSTRING_INDEX(SUBSTRING_INDEX(@@gtid_binlog_pos, ',', 1), '-', -1) AS UNSIGNED)`
  --let $raft_seqno = `SELECT VARIABLE_VALUE FROM information_schema.global_status WHERE VARIABLE_NAME = 'wsrep_last_committed'`
  --let $raft_match = `SELECT $gtid_binlog_seqno = $raft_seqno`
  if (!$raft_match)
  {
    --die FAILED: @@gtid_binlog_pos seqno ($gtid_binlog_seqno) != Raft seqno ($raft_seqno)
  }
}
