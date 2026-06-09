--source include/have_raft_plugin.inc

SELECT JSON_VALUE(SERVER_STATUS_JSON, '$.io_service.segment_router.local_segment')
  AS local_segment,
  CASE WHEN JSON_TYPE(JSON_EXTRACT(SERVER_STATUS_JSON,
           '$.io_service.segment_router.representatives')) = 'ARRAY'
       THEN JSON_LENGTH(JSON_EXTRACT(SERVER_STATUS_JSON,
           '$.io_service.segment_router.representatives'))
       ELSE 0
   END AS representatives_count FROM INFORMATION_SCHEMA.RAFT_STATUS;

SELECT JSON_PRETTY(JSON_EXTRACT(SERVER_STATUS_JSON, '$.io_service.segment_router.peers'))
    FROM INFORMATION_SCHEMA.RAFT_STATUS;

SELECT JSON_VALUE(PLUGIN_STATUS_JSON, '$.io_service.segment_router.local_segment')
  AS local_segment,
  CASE WHEN JSON_TYPE(JSON_EXTRACT(PLUGIN_STATUS_JSON,
           '$.io_service.segment_router.representatives')) = 'ARRAY'
       THEN JSON_LENGTH(JSON_EXTRACT(PLUGIN_STATUS_JSON,
           '$.io_service.segment_router.representatives'))
       ELSE 0
  END AS representatives_count FROM INFORMATION_SCHEMA.RAFT_STATUS;

SELECT JSON_PRETTY(JSON_EXTRACT(PLUGIN_STATUS_JSON, '$.io_service.segment_router.peers'))
    FROM INFORMATION_SCHEMA.RAFT_STATUS;
