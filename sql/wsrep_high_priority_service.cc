/* Copyright 2018-2023 Codership Oy <info@codership.com>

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

#include "wsrep_high_priority_service.h"
#include "wsrep_applier.h"
#include "wsrep_binlog.h"
#include "wsrep_schema.h"
#include "wsrep_xid.h"
#include "wsrep_trans_observer.h"
#include "wsrep_server_state.h"
#include "wsrep_provider_raft.h"

#include "sql_class.h" /* THD */
#include "transaction.h"
#include "debug_sync.h"
/* RLI */
#include "rpl_rli.h"
#define NUMBER_OF_FIELDS_TO_IDENTIFY_COORDINATOR 1
#define NUMBER_OF_FIELDS_TO_IDENTIFY_WORKER 2
#include "slave.h"
#include "rpl_mi.h"
#include "rpl_constants.h"
#include <mysql/psi/mysql_transaction.h>

namespace
{
/*
  Scoped mode for applying non-transactional write sets (TOI)
 */
class Wsrep_non_trans_mode
{
public:
  Wsrep_non_trans_mode(THD* thd, const wsrep::ws_meta& ws_meta)
    : m_thd(thd)
    , m_option_bits(thd->variables.option_bits)
    , m_server_status(thd->server_status)
  {
    m_thd->variables.option_bits&= ~OPTION_BEGIN;
    m_thd->server_status&= ~(SERVER_STATUS_IN_TRANS | SERVER_STATUS_IN_TRANS_READONLY);
    m_thd->wsrep_cs().enter_toi_mode(ws_meta);
  }
  ~Wsrep_non_trans_mode()
  {
    m_thd->variables.option_bits= m_option_bits;
    m_thd->server_status= m_server_status;
    m_thd->wsrep_cs().leave_toi_mode();
  }
private:
  Wsrep_non_trans_mode(const Wsrep_non_trans_mode&);
  Wsrep_non_trans_mode& operator=(const Wsrep_non_trans_mode&);
  THD* m_thd;
  ulonglong m_option_bits;
  uint m_server_status;
};
}

static void wsrep_setup_uk_and_fk_checks(THD* thd)
{
  /* Tune FK and UK checking policy. These are reset back to original
     in Wsrep_high_priority_service destructor. */
  if (wsrep_slave_UK_checks == FALSE)
    thd->variables.option_bits|= OPTION_RELAXED_UNIQUE_CHECKS;
  else
    thd->variables.option_bits&= ~OPTION_RELAXED_UNIQUE_CHECKS;

  if (wsrep_check_mode(WSREP_MODE_APPLIER_SKIP_FK_CHECKS_IN_IST) &&
      !wsrep_ready_get())
    thd->variables.option_bits|= OPTION_NO_FOREIGN_KEY_CHECKS;
  else
    thd->variables.option_bits&= ~OPTION_NO_FOREIGN_KEY_CHECKS;
}

static int apply_events(THD*                       thd,
                        Relay_log_info*            rli,
                        const wsrep::const_buffer& data,
                        wsrep::mutable_buffer&     err,
                        bool const                 include_msg)
{
  int const ret= wsrep_apply_events(thd, rli, data, err, include_msg);
  if (ret || wsrep_thd_has_ignored_error(thd))
  {
    if (ret)
    {
      wsrep_store_error(thd, err, include_msg);
    }
    wsrep_dump_rbr_buf_with_header(thd, data.data(), data.size());
  }
  return ret;
}

static void prepare_for_xa_command(THD* thd,
                                   XID* xid,
                                   enum enum_sql_command cmd)
{
  thd->lex->xid= xid;
  thd->lex->xa_opt= XA_NONE;
  thd->lex->sql_command= cmd;
  if (cmd == SQLCOM_XA_COMMIT ||
      cmd == SQLCOM_XA_ROLLBACK)
  {
    thd->variables.option_bits&= ~OPTION_BEGIN;
    thd->variables.option_bits&= ~OPTION_NOT_AUTOCOMMIT;
  }
}

static int wsrep_trans_xa_end_and_prepare(THD* thd, XID* xid)
{
  int ret= 0;
  prepare_for_xa_command(thd, xid, SQLCOM_XA_END);
  ret= trans_xa_end(thd);
  prepare_for_xa_command(thd, xid, SQLCOM_XA_PREPARE);
  ret= ret || trans_xa_prepare(thd);
  return ret;
}

/****************************************************************************
                         High priority service
*****************************************************************************/

Wsrep_high_priority_service::Wsrep_high_priority_service(THD* thd)
  : wsrep::high_priority_service(Wsrep_server_state::instance())
  , wsrep::high_priority_context(thd->wsrep_cs())
  , m_thd(thd)
  , m_applier_thd(nullptr)
  , m_rli()
{
  LEX_CSTRING db_str= { NULL, 0 };
  m_shadow.option_bits  = thd->variables.option_bits;
  m_shadow.server_status= thd->server_status;
  m_shadow.vio          = thd->net.vio;
  m_shadow.tx_isolation = thd->variables.tx_isolation;
  m_shadow.db           = (char *)thd->db.str;
  m_shadow.db_length    = thd->db.length;
  m_shadow.user_time    = thd->user_time;
  m_shadow.row_count_func= thd->get_row_count_func();
  m_shadow.wsrep_applier= thd->wsrep_applier;

  /* Disable general logging on applier threads */
  thd->variables.option_bits |= OPTION_LOG_OFF;

  /* enable binlogging regardless of log_slave_updates setting
     this is for ensuring that both local and applier transaction go through
     same commit ordering algorithm in group commit control
   */
  thd->variables.option_bits|= OPTION_BIN_LOG;

  /* Allow applying in a transaction read-only context */
  thd->tx_read_only= false;
  thd->variables.tx_read_only= false;

  thd->net.vio= 0;
  thd->reset_db(&db_str);
  thd->clear_error();
  thd->variables.tx_isolation= ISO_READ_COMMITTED;
  thd->tx_isolation          = ISO_READ_COMMITTED;

  /* From trans_begin() */
  thd->variables.option_bits|= OPTION_BEGIN;
  thd->server_status|= SERVER_STATUS_IN_TRANS;

  /* Make THD wsrep_applier so that it cannot be killed */
  thd->wsrep_applier= true;

  if (!thd->wsrep_rgi) thd->wsrep_rgi= wsrep_relay_group_init(thd, "wsrep_relay");

  m_rgi= thd->wsrep_rgi;
  m_rgi->thd= thd;
  m_rli= m_rgi->rli;
  thd_proc_info(thd, "wsrep applier idle");
}

Wsrep_high_priority_service::~Wsrep_high_priority_service()
{
  THD* thd= m_thd;
  thd->variables.option_bits = m_shadow.option_bits;
  thd->server_status         = m_shadow.server_status;
  thd->net.vio               = m_shadow.vio;
  thd->variables.tx_isolation= m_shadow.tx_isolation;
  LEX_CSTRING db_str= { m_shadow.db, m_shadow.db_length };
  thd->reset_db(&db_str);
  thd->user_time             = m_shadow.user_time;
  
  if (thd->wsrep_rgi && thd->wsrep_rgi->rli)
    delete thd->wsrep_rgi->rli->mi;
  if (thd->wsrep_rgi)
    delete thd->wsrep_rgi->rli;
  delete thd->wsrep_rgi;
  thd->wsrep_rgi= NULL;
  
  thd->set_row_count_func(m_shadow.row_count_func);
  thd->wsrep_applier         = m_shadow.wsrep_applier;
}

int Wsrep_high_priority_service::start_transaction(
  const wsrep::ws_handle& ws_handle, const wsrep::ws_meta& ws_meta)
{
  DBUG_ENTER(" Wsrep_high_priority_service::start_transaction");
  int error= m_thd->wsrep_cs().start_transaction(ws_handle, ws_meta);
  if (error)
  {
    DBUG_RETURN(error);
  }
  if (m_thd->wsrep_trx().is_xa() ||
      wsrep::prepares_transaction(ws_meta.flags()))
  {
    m_thd->variables.option_bits&= ~OPTION_BEGIN;
    m_thd->server_status&= ~SERVER_STATUS_IN_TRANS;
  }
  else
  {
    error= trans_begin(m_thd);
  }
  DBUG_RETURN(error);
}

const wsrep::transaction& Wsrep_high_priority_service::transaction() const
{
  DBUG_ENTER(" Wsrep_high_priority_service::transaction");
  DBUG_RETURN(m_thd->wsrep_trx());
}

int Wsrep_high_priority_service::next_fragment(const wsrep::ws_meta& ws_meta)
{
  DBUG_ENTER(" Wsrep_high_priority_service::next_fragment");
  DBUG_RETURN(m_thd->wsrep_cs().next_fragment(ws_meta));
}

#ifdef ENABLED_DEBUG_SYNC
/*
  Debug hook for testing the LOCK_wsrep_server_state -> THD::LOCK_thd_data
  mutex order.

  wsrep::server_state::convert_streaming_client_to_applier() calls
  adopt_transaction() with LOCK_wsrep_server_state held, and the error
  branch of Wsrep_high_priority_service::adopt_transaction()
  (wsrep_cs().before_rollback()) as well as after_apply(), store_globals()
  and release_high_priority_service() in the same server state critical
  section all acquire THD::LOCK_thd_data. Take LOCK_thd_data here so that
  both mutexes are held while the test parks this thread.
*/
void Wsrep_high_priority_service::debug_sync_hold_thd_data()
{
  DBUG_EXECUTE_IF("wsrep_server_state_then_thd_data",
                  {
                    /* The sync point must run in the context of the thread
                       which is doing the conversion, m_thd is the freshly
                       created streaming applier THD. */
                    THD *cur_thd= current_thd;
		    if (cur_thd != m_thd)
		    {
                      mysql_mutex_lock(&m_thd->LOCK_thd_data);
                      const char act[]=
                        "now "
                        "SIGNAL wsrep_server_state_then_thd_data_reached "
                        "WAIT_FOR wsrep_server_state_then_thd_data_continue";
                      DBUG_ASSERT(!debug_sync_set_action(cur_thd,
                                                       STRING_WITH_LEN(act)));
                      mysql_mutex_unlock(&m_thd->LOCK_thd_data);
		    }
                  };);
}
#endif /* ENABLED_DEBUG_SYNC */

int Wsrep_high_priority_service::adopt_transaction(
  const wsrep::transaction& transaction)
{
  DBUG_ENTER(" Wsrep_high_priority_service::adopt_transaction");
#ifdef ENABLED_DEBUG_SYNC
  debug_sync_hold_thd_data();
#endif
  /* Adopt transaction first to set up transaction meta data for
     trans begin. If trans_begin() fails for some reason, roll back
     the wsrep transaction before return. */
  m_thd->wsrep_cs().adopt_transaction(transaction);
  int ret= trans_begin(m_thd);
  if (ret)
  {
    m_thd->wsrep_cs().before_rollback();
    m_thd->wsrep_cs().after_rollback();
  }
  DBUG_RETURN(ret);
}

int Wsrep_high_priority_service::append_fragment_and_commit(
  const wsrep::ws_handle& ws_handle,
  const wsrep::ws_meta& ws_meta,
  const wsrep::const_buffer& data,
  const wsrep::xid& xid)
{
  DBUG_ENTER("Wsrep_high_priority_service::append_fragment_and_commit");
  int ret= start_transaction(ws_handle, ws_meta);
  /*
    Start transaction explicitly to avoid early commit via
    trans_commit_stmt() in append_fragment()
  */
  ret= ret || trans_begin(m_thd);
  ret= ret || wsrep_schema->append_fragment(m_thd,
                                            ws_meta.server_id(),
                                            ws_meta.transaction_id(),
                                            ws_meta.seqno(),
                                            ws_meta.flags(),
                                            data,
                                            xid);

  /*
    Note: The commit code below seems to be identical to
    Wsrep_storage_service::commit(). Consider implementing
    common utility function to deal with commit.
   */
  const bool do_binlog_commit= (opt_log_slave_updates &&
                                wsrep_gtid_mode       &&
                                m_thd->variables.gtid_seq_no);
   /*
    Write skip event into binlog if gtid_mode is on. This is to
    maintain gtid continuity.
  */
  if (do_binlog_commit)
  {
    ret= wsrep_write_skip_event(m_thd);
  }

  if (!ret)
  {
    ret= m_thd->wsrep_cs().prepare_for_ordering(ws_handle, ws_meta, true);
    Wsrep_server_state::instance().provider().wait_for_gtid(
        wsrep::gtid{ws_meta.gtid().id(), ws_meta.gtid().seqno().prev()},
        std::numeric_limits<int>::max());
  }

  ret= ret || trans_commit(m_thd);
  ret= ret || (m_thd->wsrep_cs().after_applying(), 0);

  m_thd->release_transactional_locks();

  free_root(m_thd->mem_root, MYF(MY_KEEP_PREALLOC));

  thd_proc_info(m_thd, "wsrep applier committed");

  DBUG_RETURN(ret);
}

int Wsrep_high_priority_service::remove_fragments(const wsrep::ws_meta& ws_meta)
{
  DBUG_ENTER("Wsrep_high_priority_service::remove_fragments");
  int ret= wsrep_schema->remove_fragments(m_thd,
                                          ws_meta.server_id(),
                                          ws_meta.transaction_id(),
                                          m_thd->wsrep_sr().fragments());
  DBUG_RETURN(ret);
}

int Wsrep_high_priority_service::commit(const wsrep::ws_handle& ws_handle,
                                        const wsrep::ws_meta& ws_meta)
{
  DBUG_ENTER("Wsrep_high_priority_service::commit");
  DBUG_ASSERT(m_thd->wsrep_trx().active());
  m_thd->wsrep_cs().prepare_for_ordering(ws_handle, ws_meta, true);
  thd_proc_info(m_thd, "committing");
  int ret= 0;

  const bool is_ordered= !ws_meta.seqno().is_undefined();

  /* Steal GRP related context from applier thread which handled GRP
     write set event. */
  if (m_applier_thd)
  {
      m_thd->wait_for_commit_ptr= m_applier_thd->wait_for_commit_ptr;
      m_thd->wsrep_raft_log_position= m_applier_thd->wsrep_raft_log_position;
      m_applier_thd->wait_for_commit_ptr= nullptr;
  }

  if (m_thd->wsrep_trx().is_xa())
  {
    XID xid= static_cast<const Wsrep_xid&>(m_thd->wsrep_trx().xid());
    prepare_for_xa_command(m_thd, &xid, SQLCOM_XA_COMMIT);
    ret= trans_xa_commit(m_thd);
  }
  else
  {
    if (!m_thd->transaction->stmt.is_empty())
      ret= trans_commit_stmt(m_thd);

    if (ret == 0)
      ret= trans_commit(m_thd);
  }

  if (ret == 0)
  {
    m_rgi->cleanup_context(m_thd, 0);
  }

  m_thd->release_transactional_locks();

  thd_proc_info(m_thd, "wsrep applier committed");

  if (!is_ordered)
  {
    m_thd->wsrep_cs().before_rollback();
    m_thd->wsrep_cs().after_rollback();
  }
  else if (m_thd->wsrep_trx().state() == wsrep::transaction::s_executing)
  {
    /*
      Wsrep commit was ordered but it did not go through commit time
      hooks and remains active. Cycle through commit hooks to release
      commit order and to make cleanup happen in after_applying() call.

      This is a workaround for CTAS with empty result set.
    */
    WSREP_DEBUG("Commit not finished for applier %llu", m_thd->thread_id);
    ret= ret || m_thd->wsrep_cs().before_commit() ||
      m_thd->wsrep_cs().ordered_commit() ||
      m_thd->wsrep_cs().after_commit();
  }

  m_thd->lex->sql_command= SQLCOM_END;

  free_root(m_thd->mem_root, MYF(MY_KEEP_PREALLOC));

  must_exit_= check_exit_status();
  DBUG_RETURN(ret);
}

int Wsrep_high_priority_service::rollback(const wsrep::ws_handle& ws_handle,
                                          const wsrep::ws_meta& ws_meta)
{
  DBUG_ENTER("Wsrep_high_priority_service::rollback");
  if (ws_meta.ordered())
  {
    m_thd->wsrep_cs().prepare_for_ordering(ws_handle, ws_meta, false);
  }
  else
  {
     assert(ws_meta == wsrep::ws_meta());
     assert(ws_handle == wsrep::ws_handle());
  }
  int ret;
  if (m_thd->wsrep_trx().is_xa())
  {
    XID xid= static_cast<const Wsrep_xid&>(m_thd->wsrep_trx().xid());
    prepare_for_xa_command(m_thd, &xid, SQLCOM_XA_ROLLBACK);
    ret= trans_xa_rollback(m_thd);
  }
  else
  {
    ret= (trans_rollback_stmt(m_thd) || trans_rollback(m_thd));
  }
  DBUG_EXECUTE_IF("simulate_rollback_failure_in_applier", ret= 1;);
  if (ret)
    WSREP_WARN("Wsrep_high_priority_service::rollback: trans_rollback "
               "returned %d for thd %lu (killed=%d, seqno=%lld)",
               ret, thd_get_thread_id(m_thd), m_thd->killed,
               (long long) wsrep_thd_trx_seqno(m_thd));

  WSREP_DEBUG("::rollback() thread: %lu, client_state %s "
              "client_mode %s trans_state %s killed %d",
              thd_get_thread_id(m_thd),
              wsrep_thd_client_state_str(m_thd),
              wsrep_thd_client_mode_str(m_thd),
              wsrep_thd_transaction_state_str(m_thd),
              m_thd->killed);

#ifdef ENABLED_DEBUG_SYNC
  DBUG_EXECUTE_IF("sync.wsrep_rollback_mdl_release",
                  {
                    const char act[]=
                      "now "
                      "SIGNAL sync.wsrep_rollback_mdl_release_reached "
                      "WAIT_FOR signal.wsrep_rollback_mdl_release";
                    DBUG_ASSERT(!debug_sync_set_action(m_thd,
                                                       STRING_WITH_LEN(act)));
                  };);
#endif

  m_thd->release_transactional_locks();

  free_root(m_thd->mem_root, MYF(MY_KEEP_PREALLOC));

  DBUG_RETURN(ret);
}

int Wsrep_high_priority_service::apply_toi(const wsrep::ws_meta& ws_meta,
                                           const wsrep::const_buffer& data,
                                           wsrep::mutable_buffer& err)
{
  DBUG_ENTER("Wsrep_high_priority_service::apply_toi");
  THD* thd= m_thd;
  Wsrep_non_trans_mode non_trans_mode(thd, ws_meta);
  DBUG_ASSERT(thd->m_transaction_psi == NULL);

  wsrep::client_state& client_state(thd->wsrep_cs());
  DBUG_ASSERT(client_state.in_toi());

  thd_proc_info(thd, "wsrep applier toi");

  WSREP_DEBUG("Wsrep_high_priority_service::apply_toi: %lld",
              client_state.toi_meta().seqno().get());

#ifdef ENABLED_DEBUG_SYNC
  DBUG_EXECUTE_IF("sync.wsrep_apply_toi",
                  {
                    const char act[]=
                      "now "
                      "SIGNAL sync.wsrep_apply_toi_reached "
                      "WAIT_FOR signal.wsrep_apply_toi";
                    DBUG_ASSERT(!debug_sync_set_action(thd,
                                                       STRING_WITH_LEN(act)));
                  };);
#endif

  thd->set_time();
  int ret= 0;
  if (!wsrep::rolls_back_transaction(ws_meta.flags()))
  {
    ret= apply_events(thd, m_rli, data, err, false);
    wsrep_thd_set_ignored_error(thd, false);
    trans_commit(thd);
  }

  thd->close_temporary_tables();
  thd->lex->sql_command= SQLCOM_END;

  wsrep_gtid_server.signal_waiters(thd->wsrep_current_gtid_seqno, false);
  wsrep_set_SE_checkpoint(client_state.toi_meta().gtid(),
                          wsrep_gtid_server.gtid(),
                          m_thd->wsrep_raft_log_position);

  must_exit_= check_exit_status();

  DBUG_RETURN(ret);
}

void Wsrep_high_priority_service::store_globals()
{
  wsrep_store_threadvars(m_thd);
  m_thd->wsrep_cs().acquire_ownership();
}

void Wsrep_high_priority_service::reset_globals()
{
  wsrep_reset_threadvars(m_thd);
}

void Wsrep_high_priority_service::switch_execution_context(
    wsrep::high_priority_service &orig_high_priority_service)
{
  DBUG_ENTER("Wsrep_high_priority_service::switch_execution_context");
  Wsrep_high_priority_service &orig_hps=
      static_cast<Wsrep_high_priority_service &>(orig_high_priority_service);
  m_thd->thread_stack= orig_hps.m_thd->thread_stack;
  m_applier_thd= orig_hps.m_thd;
  DBUG_VOID_RETURN;
}

int Wsrep_high_priority_service::log_dummy_write_set(const wsrep::ws_handle& ws_handle,
                                                     const wsrep::ws_meta& ws_meta,
                                                     wsrep::mutable_buffer& err)
{
  DBUG_ENTER("Wsrep_high_priority_service::log_dummy_write_set");
  int ret= 0;
  DBUG_PRINT("info",
             ("Wsrep_high_priority_service::log_dummy_write_set: seqno=%lld",
              ws_meta.seqno().get()));
#ifdef ENABLED_DEBUG_SYNC
  DBUG_EXECUTE_IF("sync.wsrep_log_dummy_write_set",
                  {
                    const char act[]=
                      "now "
                      "SIGNAL sync.wsrep_log_dummy_write_set_reached ";
                    DBUG_ASSERT(!debug_sync_set_action(m_thd,
                                                       STRING_WITH_LEN(act)));
                  };);
#endif

  if (ws_meta.ordered())
  {
    /* Steal GRP related context from applier thread which handled GRP
       write set event. */
    if (m_applier_thd && m_applier_thd->wait_for_commit_ptr)
    {
      m_thd->wait_for_commit_ptr= m_applier_thd->wait_for_commit_ptr;
      m_thd->wsrep_raft_log_position= m_applier_thd->wsrep_raft_log_position;
      m_applier_thd->wait_for_commit_ptr= nullptr;
    }

    wsrep::client_state& cs(m_thd->wsrep_cs());
    if (!cs.transaction().active())
    {
      cs.start_transaction(ws_handle, ws_meta);
    }
    adopt_apply_error(err);
    WSREP_DEBUG("Log dummy write set %lld", ws_meta.seqno().get());
    ret= cs.provider().commit_order_enter(ws_handle, ws_meta);
    if (!(ret && opt_log_slave_updates && wsrep_gtid_mode &&
          m_thd->variables.gtid_seq_no))
    {
      cs.before_rollback();
      cs.after_rollback();
    }

    if (!WSREP_EMULATE_BINLOG(m_thd) && !get_provider_raft())
    {
      wsrep_register_for_group_commit(m_thd);
      /* wait_for_prior_commit() ensures that all preceding transactions
         have been committed and seqno has been synced into
         storage engine. We don't release commit order here yet to
         avoid following transactions to sync seqno before
         wsrep_set_SE_checkpoint() below returns. This effectively pauses
         group commit for the checkpoint operation, but is the only way to
         ensure proper ordering. Note that GRP provider hooks directly to
         group commit mechanishm, so this is necessary only for Galera
         library.*/
      m_thd->wait_for_prior_commit();
    }

    WSREP_DEBUG("checkpointing dummy write set %lld", ws_meta.seqno().get());
    wsrep_set_SE_checkpoint(ws_meta.gtid(), wsrep_gtid_server.gtid(),
                            m_thd->wsrep_raft_log_position);

    if (!WSREP_EMULATE_BINLOG(m_thd) && !get_provider_raft())
    {
      wsrep_unregister_from_group_commit(m_thd);
    }
    ret= ret || cs.provider().commit_order_leave(ws_handle, ws_meta, err);
    cs.after_applying();
  }

  MYSQL_ROLLBACK_TRANSACTION(m_thd->m_transaction_psi);
  m_thd->m_transaction_psi= NULL;

  DBUG_RETURN(ret);
}

void Wsrep_high_priority_service::adopt_apply_error(wsrep::mutable_buffer& err)
{
  m_thd->wsrep_cs().adopt_apply_error(err);
}

void Wsrep_high_priority_service::debug_crash(const char* crash_point)
{
  DBUG_ASSERT(m_thd == current_thd);
  DBUG_EXECUTE_IF(crash_point, DBUG_SUICIDE(););
}

/****************************************************************************
                           Applier service
*****************************************************************************/

Wsrep_applier_service::Wsrep_applier_service(THD* thd)
  : Wsrep_high_priority_service(thd)
{
  thd->wsrep_applier_service= this;
  thd->wsrep_cs().open(wsrep::client_id(thd->thread_id));
  thd->wsrep_cs().before_command();
  thd->wsrep_cs().debug_log_level(wsrep_debug);
  if (!thd->slave_thread)
    thd->system_thread_info.rpl_sql_info=
      new rpl_sql_thread_info(thd->wsrep_rgi->rli->mi->rpl_filter);
}

Wsrep_applier_service::~Wsrep_applier_service()
{
  if (!m_thd->slave_thread)
    delete m_thd->system_thread_info.rpl_sql_info;
  m_thd->wsrep_cs().after_command_before_result();
  m_thd->wsrep_cs().after_command_after_result();
  m_thd->wsrep_cs().close();
  m_thd->wsrep_cs().cleanup();
  m_thd->wsrep_applier_service= NULL;
}

int Wsrep_applier_service::apply_write_set(const wsrep::ws_meta& ws_meta,
                                           const wsrep::const_buffer& data,
                                           wsrep::mutable_buffer& err)
{
  DBUG_ENTER("Wsrep_applier_service::apply_write_set");
  THD* thd= m_thd;

  thd->variables.option_bits |= OPTION_BEGIN;
  thd->variables.option_bits |= OPTION_GTID_BEGIN;
  thd->variables.option_bits |= OPTION_NOT_AUTOCOMMIT;
  DBUG_ASSERT(thd->wsrep_trx().active());
  DBUG_ASSERT(thd->wsrep_trx().state() == wsrep::transaction::s_executing ||
              (thd->wsrep_trx().state() == wsrep::transaction::s_prepared &&
               thd->wsrep_trx().is_xa()));

  thd_proc_info(thd, "applying write set");

  /* moved dbug sync point here, after possible THD switch for SR transactions
     has ben done
  */
#ifdef ENABLED_DEBUG_SYNC
  /* Allow tests to block the applier thread using the DBUG facilities */
  DBUG_EXECUTE_IF("sync.wsrep_apply_cb",
                 {
                   const char act[]=
                     "now "
                     "SIGNAL sync.wsrep_apply_cb_reached "
                     "WAIT_FOR signal.wsrep_apply_cb";
                   DBUG_ASSERT(!debug_sync_set_action(thd,
                                                      STRING_WITH_LEN(act)));
                 };);
#endif /* ENABLED_DEBUG_SYNC */

  wsrep_setup_uk_and_fk_checks(thd);
  int ret= apply_events(thd, m_rli, data, err, true);

  if (!ret)
  {
    if (wsrep::prepares_transaction(ws_meta.flags()))
    {
      DBUG_ASSERT(thd->wsrep_trx().is_xa());
      XID xid= static_cast<const Wsrep_xid&>(thd->wsrep_trx().xid());
      ret= wsrep_trans_xa_end_and_prepare(thd, &xid);
      thd->mdl_context.release_statement_locks();
    }

    if (!wsrep::commits_transaction(ws_meta.flags()))
    {
      thd->wsrep_cs().fragment_applied(ws_meta.seqno());
    }
  }

  thd->close_temporary_tables();

  thd_proc_info(thd, "wsrep applied write set");

  thd->variables.option_bits &= ~OPTION_GTID_BEGIN;
  DBUG_RETURN(ret);
}

struct Wsrep_apply_nbo_args
{
  THD *thd;
  wsrep::ws_meta ws_meta;
  wsrep::const_buffer data;
  Wsrep_nbo_notify_context* notify;
};

static void* process_apply_nbo(void *args_ptr)
{
  Wsrep_apply_nbo_args* args= static_cast<Wsrep_apply_nbo_args*>(args_ptr);
  /* Make private copy of the data, buffer from provider is not guaranteed
     to stay valid when the applier continues in apply_nbo_begin(). */
  wsrep::mutable_buffer data;
  wsrep::mutable_buffer unused;
  data.push_back(static_cast<const char*>(args->data.ptr()),
                 static_cast<const char*>(args->data.ptr()) + args->data.size());
  THD *thd= args->thd;
  int apply_err;
  if (my_thread_init())
  {
      WSREP_ERROR("Failed to create/initialize NBO worker thread");
      apply_err= 1;
      goto error;
  }

  thd->thread_stack= (char*)&thd;
  thd->store_globals();
  thd->security_ctx->skip_grants();
  thd->real_id= pthread_self();
  thd->net.vio= 0;
  thd->clear_error();
  thd->variables.tx_isolation= ISO_READ_COMMITTED;
  thd->tx_isolation          = ISO_READ_COMMITTED;

  thd->wsrep_applier= true;
  server_threads.insert(thd);
  mysql_thread_set_psi_id(thd->thread_id);
  thd->system_thread= SYSTEM_THREAD_SLAVE_SQL;
  thd_proc_info(thd, "wsrep NBO worker");

  /* From trans_begin() */
  thd->variables.option_bits|= OPTION_BEGIN;
  thd->server_status|= SERVER_STATUS_IN_TRANS;
  thd->wsrep_rgi= wsrep_relay_group_init(thd, "wsrep_relay");
  thd->wsrep_rgi->thd= thd;
  thd->system_thread_info.rpl_sql_info=
    new rpl_sql_thread_info(thd->wsrep_rgi->rli->mi->rpl_filter);
  thd->prior_thr_create_utime= thd->start_utime= microsecond_interval_timer();
  thd->mark_connection_idle();
  thd->reset_for_next_command(true);

  thd->wsrep_nbo_ctx.set_notifier(args->notify);
  wsrep_open(thd);
  if (wsrep_before_command(thd))
  {
    WSREP_ERROR("NBO worker wsrep_before_command() failed");
    apply_err= 1;
    goto error;
  }
  if (thd->wsrep_cs().enter_nbo_mode(args->ws_meta))
  {
    WSREP_ERROR("NBO worker enter_nbo_mode() failed");
    apply_err= 1;
    goto error;
  }

  apply_err= wsrep_apply_events(thd, thd->wsrep_rgi->rli,
                                {data.data(), data.size()}, unused, false);
  if (apply_err || wsrep_thd_has_ignored_error(thd))
  {
    wsrep_thd_set_ignored_error(thd, false);
    if (apply_err && thd->wsrep_nbo_ctx.notifier())
    {
      wsrep::mutable_buffer err;
      wsrep_store_error(thd, err, true);
      thd->wsrep_nbo_ctx.set_error(err);
    }
    wsrep_dump_rbr_buf_with_header(thd, data.data(), data.size());
  }

  if (wsrep_current_error(thd))
  {
    trans_rollback(thd);
  }
  else
  {
    trans_commit(thd);
  }

  delete thd->system_thread_info.rpl_sql_info;
  if (thd->wsrep_rgi && thd->wsrep_rgi->rli)
    delete thd->wsrep_rgi->rli->mi;
  if (thd->wsrep_rgi)
    delete thd->wsrep_rgi->rli;
  delete thd->wsrep_rgi;
  thd->wsrep_rgi= NULL;

  thd->close_temporary_tables();
  thd->lex->sql_command= SQLCOM_END;

error:
  /* Nowhere to report the error. */
  thd->wsrep_cs().reset_error();
  wsrep_after_command_ignore_result(thd);
  wsrep_close(thd);
  if (thd->wsrep_nbo_ctx.notifier())
  {
    thd->wsrep_nbo_ctx.notify(apply_err);
  }
  server_threads.erase(thd);
  delete thd;
  delete args;

  my_thread_end();

  return 0;
}

int Wsrep_applier_service::apply_nbo_begin(const wsrep::ws_meta& ws_meta,
                                           const wsrep::const_buffer& data,
                                           wsrep::mutable_buffer& err)
{
  DBUG_ENTER("Wsrep_applier_service::apply_nbo_begin");
  if (wsrep::rolls_back_transaction(ws_meta.flags()))
  {
    if (!ws_meta.gtid().is_undefined())
    {
      wsrep_set_SE_checkpoint(ws_meta.gtid(),wsrep_gtid_server.gtid(),
                              m_thd->wsrep_raft_log_position);
    }
    must_exit_= check_exit_status();
    DBUG_RETURN(0);
  }
  /*
    - Allocate a new THD and launch worker thread for NBO
    - If thread creation is successful, wait for signal from worker thread.
      Else delete THD and return error.
   */
  THD *thd= new THD(next_thread_id(), false);
  /* Disable general logging on applier threads */
  thd->variables.option_bits |= OPTION_LOG_OFF;
  /* Enable binlogging if opt_log_slave_updates is set */
  if (opt_log_slave_updates)
    thd->variables.option_bits|= OPTION_BIN_LOG;
  else
    thd->variables.option_bits&= ~(OPTION_BIN_LOG);

  Wsrep_nbo_notify_context notify_ctx(&m_thd->LOCK_thd_data,
                                      &m_thd->COND_wsrep_thd);
  Wsrep_apply_nbo_args* args= new Wsrep_apply_nbo_args{
    thd, ws_meta, data, &notify_ctx};
  pthread_t th;
  if (mysql_thread_create(key_wsrep_nbo_worker, &th, NULL, &process_apply_nbo, args)) {
    WSREP_ERROR("Failed to allocate THD for NBO execution");
    delete args;
    DBUG_RETURN(1);
  }
  pthread_detach(th);
  int apply_err = notify_ctx.wait(err);

  if (!ws_meta.gtid().is_undefined())
  {
    wsrep_set_SE_checkpoint(ws_meta.gtid(), wsrep_gtid_server.gtid(),
                            m_thd->wsrep_raft_log_position);
  }
  must_exit_= check_exit_status();

  DBUG_RETURN(apply_err);
}

void Wsrep_applier_service::after_apply()
{
  DBUG_ENTER("Wsrep_applier_service::after_apply");
  wsrep_after_apply(m_thd);
  DBUG_VOID_RETURN;
}

bool Wsrep_applier_service::check_exit_status() const
{
  bool ret= false;
  mysql_mutex_lock(&LOCK_wsrep_slave_threads);
  if (wsrep_slave_count_change < 0)
  {
    ++wsrep_slave_count_change;
    ret= true;
  }
  mysql_mutex_unlock(&LOCK_wsrep_slave_threads);
  return ret;
}

/****************************************************************************
                            Prepared replayer service
*****************************************************************************/

int Wsrep_prepared_replayer_service::replay()
{
  if (m_thd->wsrep_trx().is_streaming())
  {
    return replay_from_storage();
  }
  else
  {
    return replay_empty();
  }
}

int Wsrep_prepared_replayer_service::replay_from_storage()
{
  DBUG_ASSERT(m_thd->wsrep_trx().is_streaming());
  const wsrep::stid stid(m_thd->wsrep_trx().server_id(),
                         m_thd->wsrep_trx().id(),
                         m_thd->wsrep_cs().id());
  const wsrep::ws_meta meta(stid);

  m_thd->variables.option_bits&= ~OPTION_BEGIN;
  m_thd->server_status&= ~SERVER_STATUS_IN_TRANS;
  int ret= wsrep_schema->replay_transaction(m_thd,
                                            m_rli,
                                            meta,
                                            m_thd->wsrep_sr().fragments(),
                                            false);
  if (!ret)
  {
    DBUG_ASSERT(m_thd->transaction->xid_state.is_explicit_XA());
    ret= wsrep_trans_xa_end_and_prepare(m_thd, &m_xid);
    ret= ret || wsrep_restore_prepared_transaction(m_thd, &m_xid);
  }
  return ret;
}

int Wsrep_prepared_replayer_service::replay_empty()
{
  prepare_for_xa_command(m_thd, &m_xid, SQLCOM_XA_START);
  int ret= trans_xa_start(m_thd);
  ret= ret || wsrep_trans_xa_end_and_prepare(m_thd, &m_xid);
  ret= ret || wsrep_restore_prepared_transaction(m_thd, &m_xid);
  return ret;
}

/****************************************************************************
                           Replayer service
*****************************************************************************/

Wsrep_replayer_service::Wsrep_replayer_service(THD* replayer_thd, THD* orig_thd)
  : Wsrep_high_priority_service(replayer_thd)
  , m_orig_thd(orig_thd)
  , m_da_shadow()
  , m_replay_status()
{
  /* Response must not have been sent to client */
  DBUG_ASSERT(!orig_thd->get_stmt_da()->is_sent());
  /* PS reprepare observer should have been removed already
     open_table() will fail if we have dangling observer here */
  DBUG_ASSERT(!orig_thd->m_reprepare_observer);
  /* Replaying should happen always from after_statement() hook
     after rollback, which should guarantee that there are no
     transactional locks */
  DBUG_ASSERT(!orig_thd->mdl_context.has_transactional_locks());

  replayer_thd->system_thread_info.rpl_sql_info=
    new rpl_sql_thread_info(replayer_thd->wsrep_rgi->rli->mi->rpl_filter);

  /* Make a shadow copy of diagnostics area and reset */
  m_da_shadow.status= orig_thd->get_stmt_da()->status();
  if (m_da_shadow.status == Diagnostics_area::DA_OK)
  {
    m_da_shadow.affected_rows= orig_thd->get_stmt_da()->affected_rows();
    m_da_shadow.last_insert_id= orig_thd->get_stmt_da()->last_insert_id();
    strmake(m_da_shadow.message, orig_thd->get_stmt_da()->message(),
            sizeof(m_da_shadow.message) - 1);
  }
  orig_thd->get_stmt_da()->reset_diagnostics_area();

  /* Release explicit locks */
  if (orig_thd->locked_tables_mode && orig_thd->lock)
  {
    WSREP_WARN("releasing table lock for replaying (%llu)",
               orig_thd->thread_id);
    orig_thd->locked_tables_list.unlock_locked_tables(orig_thd);
    orig_thd->variables.option_bits&= ~(OPTION_TABLE_LOCK);
  }

  thd_proc_info(orig_thd, "wsrep replaying trx");

  /*
    Switch execution context to replayer_thd and prepare it for
    replay execution.
  */
  /* Copy thd vars from orig_thd before reset, otherwise reset
     for orig thd clears thread local storage before copy. */
  wsrep_assign_from_threadvars(replayer_thd);
  wsrep_reset_threadvars(orig_thd);
  wsrep_store_threadvars(replayer_thd);
  wsrep_open(replayer_thd);
  wsrep_before_command(replayer_thd);
  replayer_thd->wsrep_cs().clone_transaction_for_replay(orig_thd->wsrep_trx());
}

Wsrep_replayer_service::~Wsrep_replayer_service()
{
  /* Switch execution context back to original. */
  wsrep_after_apply(m_thd);
  wsrep_after_command_ignore_result(m_thd);
  wsrep_close(m_thd);
  wsrep_reset_threadvars(m_thd);
  wsrep_store_threadvars(m_orig_thd);

  DBUG_ASSERT(!m_orig_thd->get_stmt_da()->is_sent());
  DBUG_ASSERT(!m_orig_thd->get_stmt_da()->is_set());

  delete m_thd->system_thread_info.rpl_sql_info;
  m_thd->system_thread_info.rpl_sql_info= nullptr;

  if (m_replay_status == wsrep::provider::success)
  {
    DBUG_ASSERT(m_thd->wsrep_cs().current_error() == wsrep::e_success);
    m_orig_thd->reset_kill_query();
    my_ok(m_orig_thd, m_da_shadow.affected_rows, m_da_shadow.last_insert_id);
  }
  else if (m_replay_status == wsrep::provider::error_certification_failed)
  {
    wsrep_override_error(m_orig_thd, ER_LOCK_DEADLOCK);
  }
  else
  {
    DBUG_ASSERT(0);
    WSREP_ERROR("trx_replay failed for: %d, schema: %s, query: %s",
                m_replay_status,
                m_orig_thd->db.str, wsrep_thd_query(m_orig_thd));
    unireg_abort(1);
  }
}

int Wsrep_replayer_service::apply_write_set(const wsrep::ws_meta& ws_meta,
                                            const wsrep::const_buffer& data,
                                            wsrep::mutable_buffer& err)
{
  DBUG_ENTER("Wsrep_replayer_service::apply_write_set");
  DBUG_ASSERT(m_thd->wsrep_trx().active());
  DBUG_ASSERT(m_thd->wsrep_trx().state() == wsrep::transaction::s_replaying);

#ifdef ENABLED_DEBUG_SYNC
  /* Allow tests to block the replayer thread using the DBUG facilities */
  DBUG_EXECUTE_IF("sync.wsrep_replay_cb",
                 {
                   const char act[]=
                     "now "
                     "SIGNAL sync.wsrep_replay_cb_reached "
                     "WAIT_FOR signal.wsrep_replay_cb";
                   DBUG_ASSERT(!debug_sync_set_action(m_thd,
                                                      STRING_WITH_LEN(act)));
                 };);
#endif

  wsrep_setup_uk_and_fk_checks(m_thd);

  int ret= 0;
  if (!wsrep::starts_transaction(ws_meta.flags()))
  {
    if (m_thd->wsrep_trx().is_xa())
    {
      m_thd->variables.option_bits&= ~OPTION_BEGIN;
      m_thd->server_status&= ~SERVER_STATUS_IN_TRANS;
      m_thd->close_temporary_tables();
    }

    DBUG_ASSERT(m_thd->wsrep_trx().is_streaming());
    ret= wsrep_schema->replay_transaction(m_thd,
                                          m_rli,
                                          ws_meta,
                                          m_thd->wsrep_sr().fragments(),
                                          true);
    if (!ret && m_thd->wsrep_trx().is_xa())
    {
      m_thd->wsrep_cs().fragment_applied(ws_meta.seqno());
      XID xid= static_cast<const Wsrep_xid&>(m_thd->wsrep_trx().xid());
      ret= wsrep_trans_xa_end_and_prepare(m_thd, &xid);
    }
  }
  ret= ret || apply_events(m_thd, m_rli, data, err, true);
  m_thd->close_temporary_tables();
  if (!ret && !wsrep::commits_transaction(ws_meta.flags()))
  {
    m_thd->wsrep_cs().fragment_applied(ws_meta.seqno());
  }

  thd_proc_info(m_thd, "wsrep replayed write set");
  DBUG_RETURN(ret);
}
