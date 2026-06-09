/* Copyright 2025 Codership Oy <http://www.codership.com>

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

#include "my_global.h"

#include "raft_state.h"
#include "raft_logger.h"

void Raft_disconnected::handle_cc(const std::shared_ptr<const craft::CcEvent> &)
{
  CRAFT_RUNTIME_ERROR("Got CC in disconnected state");
}

void Raft_disconnected::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &)
{
  raft::log_info() << "Got request in disconnected state, ignoring";
}

void Raft_disconnected::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &)
{
  CRAFT_RUNTIME_ERROR("Got client config in disconnected state");
}

void Raft_connecting::handle_cc(
    const std::shared_ptr<const craft::CcEvent> &event)
{
  if (event->cert_result())
  {
    /* Does not carry client change information. */
    return;
  }

  m_handler.become_connected(event);
  m_handler.deliver_primary(event);
  /* In bootstrap process the first primary event contains self. */
  if (m_handler.contains_own_client(*event))
  {
    m_handler.become_primary(event);
    m_handler.become_synced();
  }
}

void Raft_connecting::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  /*
    Drop all requests which failed certification, they have no effect.
   */
  if (event->cert_result())
  {
    return;
  }
  /*
    When connecting, become connected on first request_event which
    has been certified successfully. This is to move the server side
    from initialized to joining state to start applying.
  */
  m_handler.become_connected(event);
  m_handler.deliver_request(event);
}

void Raft_connecting::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  raft::log_warn() << "Got client config while connecting, ignoring";
}

void Raft_connected::handle_cc(
    const std::shared_ptr<const craft::CcEvent> &event)
{
  if (event->cert_result())
  {
    /* In connected and primary states, store skipped CC events as
     * they may arrive after certified events and contain sufficient
     * information about the quorum that must be persisted. */
    if (event->cert_result() == craft::Certifier::skip)
    {
      m_handler.persist_cc_event(event);
    }
    return;
  }

  const auto contains_own_client= m_handler.contains_own_client(*event);
  if (contains_own_client)
  {
    m_handler.become_primary(event);
  }
  m_handler.deliver_primary(event);
  if (contains_own_client && !m_handler.is_active_donor())
  {
    m_handler.become_synced();
  }
}

void Raft_connected::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  m_handler.deliver_request(event);
}

void Raft_connected::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  raft::log_warn() << "Got client config while connected, ignoring";
}

void Raft_primary::handle_cc(const std::shared_ptr<const craft::CcEvent> &event)
{
  if (event->cert_result())
  {
    /* In connected and primary states, store skipped CC events as
     * they may arrive after certified events and contain sufficient
     * information about the quorum that must be persisted. */
    if (event->cert_result() == craft::Certifier::skip)
    {
      m_handler.persist_cc_event(event);
    }
    return;
  }

  if (!m_handler.contains_own_client(*event))
  {
    /* Discard this event to avoid confusing logging on server side.
       Reconnect starting from previous index. */
    raft::log_info() << "CC at index " << event->index()
                    << " does not contain self";

    m_handler.deliver_non_primary(event);
    m_handler.start_reconnect();
  }
  else
  {
    m_handler.deliver_primary(event);
  }
}

void Raft_primary::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  m_handler.deliver_request(event);
}

void Raft_primary::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  m_handler.deliver_client_config(event);
}

void Raft_paused::set_up()
{
  DBUG_ASSERT(m_state_to_return);
  DBUG_ASSERT(m_pause_queue.empty());
}

void Raft_paused::tear_down()
{
  /* Process undelivered events if any */
  while (!m_pause_queue.empty())
  {
    auto event= m_pause_queue.front();
    m_handler.apply_event(event);
    m_pause_queue.pop_front();
  }
  m_state_to_return= nullptr;
}

void Raft_paused::handle_cc(const std::shared_ptr<const craft::CcEvent> &event)
{
  m_pause_queue.push_back(event);
}

void Raft_paused::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  m_pause_queue.push_back(event);
}

void Raft_paused::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  /* Config events are delivered in paused state to allow RSU to happen
     from multiple client sessions concurrently. */
  m_handler.deliver_client_config(event);
}

void Raft_disconnecting::handle_cc(
    const std::shared_ptr<const craft::CcEvent> &event)
{

  /* If there are no servers left, the quorum is lost and there is noting
     else to do than deliver disconnected event. */
  if (event->servers().empty())
  {
    m_handler.deliver_disconnected(event->index());
    return;
  }

  /* Always deliver primary event if there was a change in clients*/
  if (event->cert_result() == craft::Certifier::result::success)
  {
    m_handler.deliver_primary(event);
  }
}

void Raft_disconnecting::handle_request(
    const std::shared_ptr<const craft::RequestEvent> &event)
{
  m_handler.deliver_request(event);
}

void Raft_disconnecting::handle_client_config(
    const std::shared_ptr<const craft::ClientConfigEvent> &event)
{
  raft::log_warn() << "Got client config while disconnecting, ignoring";
}
