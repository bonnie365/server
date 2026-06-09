/* Copyright 2022 Codership Oy <http://www.codership.com>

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

#ifndef RAFT_STATE_H
#define RAFT_STATE_H

#include "craft/event.hpp"

#include <deque>

/**
 * State machine for the replication service.
 */

struct Raft_state_handler
{
  virtual ~Raft_state_handler()= default;
  /** Return true if the event contains the own client. */
  virtual bool contains_own_client(const craft::CcEvent &) const= 0;
  /** Return true if the node is an active SST donor. */
  virtual bool is_active_donor() const= 0;
  /** Persist CC event by storing its position in the server. */
  virtual void
  persist_cc_event(const std::shared_ptr<const craft::CcEvent> &)= 0;
  /** Become connected to the cluster. */
  virtual void
  become_connected(const std::shared_ptr<const craft::CertifiedEvent> &)= 0;
  /** Deliver the primary event to the node. */
  virtual void
  deliver_primary(const std::shared_ptr<const craft::CcEvent> &)= 0;
  /** Become primary. */
  virtual void
  become_primary(const std::shared_ptr<const craft::CcEvent> &)= 0;
  /** Deliver the non-primary event to the node. */
  virtual void
  deliver_non_primary(const std::shared_ptr<const craft::CcEvent> &)= 0;
  /** Deliver the disconnected event to the node. */
  virtual void deliver_disconnected(craft::Index)= 0;
  /** Become synced. */
  virtual void become_synced()= 0;
  /** Start reconnect. */
  virtual void start_reconnect()= 0;
  /** Deliver the client config event to the node. */
  virtual void deliver_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &)= 0;
  /** Deliver the request event to the node. */
  virtual void
  deliver_request(const std::shared_ptr<const craft::RequestEvent> &)= 0;
  /** Apply the event to the node. */
  virtual void apply_event(const std::shared_ptr<const craft::Event> &)= 0;
};

struct Raft_state
{
  virtual ~Raft_state()= default;
  virtual const char *name()= 0;
  virtual void set_up() {}
  virtual void tear_down() {}
  virtual void handle_cc(const std::shared_ptr<const craft::CcEvent> &)= 0;
  virtual void
  handle_request(const std::shared_ptr<const craft::RequestEvent> &)= 0;
  virtual void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &)= 0;
};

struct Raft_disconnected : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "disconnected"; }
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &) override;
  void
  handle_request(const std::shared_ptr<const craft::RequestEvent> &) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_disconnected(Raft_state_handler &handler) : m_handler{handler} {}
};

struct Raft_connecting : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "connecting"; }
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &event) override;
  void handle_request(
      const std::shared_ptr<const craft::RequestEvent> &event) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_connecting(Raft_state_handler &handler) : m_handler{handler} {}
};

struct Raft_connected : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "connected"; }
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &event) override;
  void handle_request(
      const std::shared_ptr<const craft::RequestEvent> &event) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_connected(Raft_state_handler &handler) : m_handler{handler} {}
};

struct Raft_primary : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "primary"; }
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &event) override;
  void handle_request(
      const std::shared_ptr<const craft::RequestEvent> &event) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_primary(Raft_state_handler &handler) : m_handler{handler} {}
};

struct Raft_paused : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "paused"; }
  void set_up() override;
  void tear_down() override;
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &event) override;
  void handle_request(
      const std::shared_ptr<const craft::RequestEvent> &event) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_paused(Raft_state_handler &handler) : m_handler{handler} {}
  /* A queue to store events while the provider is paused. */
  std::deque<std::shared_ptr<const craft::Event>> m_pause_queue;
  Raft_state *m_state_to_return{};
};

struct Raft_disconnecting : Raft_state
{
  Raft_state_handler &m_handler;
  const char *name() override { return "disconnecting"; }
  void handle_cc(const std::shared_ptr<const craft::CcEvent> &event) override;
  void handle_request(
      const std::shared_ptr<const craft::RequestEvent> &event) override;
  void handle_client_config(
      const std::shared_ptr<const craft::ClientConfigEvent> &) override;
  Raft_disconnecting(Raft_state_handler &handler) : m_handler{handler} {}
};

#endif /* RAFT_STATE_H */
