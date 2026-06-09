/*
 * Copyright (C) 2025 MariaDB plc
 *
 * This file is dual licensed under GPLv2 and a Commercial License.
 * You may choose to use this file under either license.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

#ifndef CRAFT_CLIENT_INFO_HPP
#define CRAFT_CLIENT_INFO_HPP

#include "craft/buffer.hpp"
#include "craft/clock.hpp"
#include "craft/incarnation_id.hpp"
#include "craft/id.hpp"
#include "craft/state_id.hpp"
#include "craft/types.hpp"

#include "protocol.capnp.h"

#include <set>

namespace craft {
class ClientInfo {
public:
  /* Capability flags */
  struct Capabilities {
    static constexpr uint32_t none = 0x0;
    static constexpr uint32_t result_reconstruction = 0x1;
  };


  ClientInfo()
    : id_()
    , incarnation_()
    , state_id_()
    , session_token_()
    , session_timeout_()
    , capabilities_(0)
  {
  }

  /** Construct ClientInfo.
   * @param id Identifier
   * @param incarnation incarnation of this instance.
   * @param state_id StateId representing durable state
   * @param session_token Token for this client session.
   * @param app_meta Application meta data.
   * @param capabilities Capability flags. */
  ClientInfo(const Id& id, IncarnationId incarnation, const StateId& state_id,

    Index session_token, Clock::duration session_timeout,
    const ConstBuffer& app_meta, uint32_t capabilities)
    : id_ { id }
    , incarnation_ { incarnation }
    , state_id_ { state_id }
    , session_token_ { session_token }
    , session_timeout_(session_timeout)
    , meta_ { app_meta }
    , capabilities_(capabilities)
  {
    assert(! id_.is_nil());
    assert(! incarnation_.is_nil());
    assert(! state_id.is_nil());
    assert(session_timeout_.count() > 0);
  }

  const Id& id() const { return id_; }
  IncarnationId incarnation() const { return incarnation_; }
  const StateId& state_id() const { return state_id_; }
  Index session_token() const { return session_token_; }
  Clock::duration session_timeout() const { return session_timeout_; }
  const Buffer& app_meta() const { return meta_; }
  uint32_t capabilities() const { return capabilities_; }
  bool operator<(const craft::ClientInfo& other) const
  {
    return (id_ < other.id_);
  }
  bool operator==(const craft::ClientInfo& other) const
  {
    return (id_ == other.id_ && incarnation_ == other.incarnation_
      && state_id_ == other.state_id_ && session_token_ == other.session_token_
      && session_timeout_ == other.session_timeout_
      && capabilities_ == other.capabilities_);
  }

  void write_capnp(craftp::ClientInfo::Builder&) const;
  void read_capnp(craftp::ClientInfo::Reader&);
  void print(std::ostream&) const;

private:
  Id id_;
  IncarnationId incarnation_;
  StateId state_id_;
  Index session_token_;
  Clock::duration session_timeout_;
  Buffer meta_;
  uint32_t capabilities_;
};

using ClientInfoList = std::set<craft::ClientInfo>;

void write_capnp(const ClientInfoList&,
  ::capnp::List<craftp::ClientInfo, capnp::Kind::STRUCT>::Builder&);
ClientInfoList read_capnp(
  ::capnp::List<craftp::ClientInfo, capnp::Kind::STRUCT>::Reader);


ClientInfoList::const_iterator find(const ClientInfoList&, const Id& client_id);

std::ostream& operator<<(std::ostream& os, const craft::ClientInfo& ci);
} // namespace craft

#endif // CRAFT_CLIENT_INFO_HPP
